cmake_minimum_required(VERSION 3.23)

project(curlee VERSION 1.13.1 LANGUAGES C CXX)

include(GNUInstallDirs)

# Build identifier info for `curlee --version`.
set(CURLEE_SEMVER "${PROJECT_VERSION}")

execute_process(
  COMMAND git rev-parse --short=8 HEAD
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  OUTPUT_VARIABLE CURLEE_GIT_SHA
  OUTPUT_STRIP_TRAILING_WHITESPACE
  ERROR_QUIET
  RESULT_VARIABLE CURLEE_GIT_SHA_RESULT
)
if(NOT CURLEE_GIT_SHA_RESULT EQUAL 0)
  set(CURLEE_GIT_SHA "")
endif()

if(CMAKE_CONFIGURATION_TYPES)
  set(CURLEE_BUILD_TYPE_DEF "$<CONFIG>")
elseif(CMAKE_BUILD_TYPE)
  set(CURLEE_BUILD_TYPE_DEF "${CMAKE_BUILD_TYPE}")
else()
  set(CURLEE_BUILD_TYPE_DEF "Unknown")
endif()

function(curlee_add_build_info target)
  # CURLEE_RUNTIME_DIR is deliberately relative. cli_impl.ipp's
  # runtime_file() resolves it without the cwd: CURLEE_RUNTIME_DIR
  # env override, then runtime/ next to the executable or in an
  # ancestor of it (/proc/self/exe; build tree reaches
  # <src>/runtime), then this value as a cwd-relative fallback.
  # An absolute source path would embed the build machine's
  # checkout path in every binary, breaking bit-reproducibility.
  target_compile_definitions(${target} PRIVATE
    CURLEE_VERSION=\"${CURLEE_SEMVER}\"
    CURLEE_GIT_SHA=\"${CURLEE_GIT_SHA}\"
    CURLEE_BUILD_TYPE=\"${CURLEE_BUILD_TYPE_DEF}\"
    CURLEE_RUNTIME_DIR=\"runtime\"
  )
  # Reproducible builds: rewrite absolute source/build paths in
  # __FILE__ (asserts), DWARF and coverage data to "." so binaries
  # built from different checkout locations are bit-identical.
  # -ffile-prefix-map already implies the debug/macro maps; they
  # are spelled out so the intent survives flag refactors.
  if(NOT MSVC)
    target_compile_options(${target} PRIVATE
      -ffile-prefix-map=${CMAKE_SOURCE_DIR}=.
      -fdebug-prefix-map=${CMAKE_SOURCE_DIR}=.
      -fmacro-prefix-map=${CMAKE_SOURCE_DIR}=.
      -ffile-prefix-map=${CMAKE_BINARY_DIR}=.
      -fdebug-prefix-map=${CMAKE_BINARY_DIR}=.
      -fmacro-prefix-map=${CMAKE_BINARY_DIR}=.
    )
  endif()
endfunction()

# Curlee is Linux-only (issue #388). The presets, CI matrix, release
# artifacts and install layout all assume Linux, so configuring anywhere
# else fails loudly instead of producing an untested, unsupported tree.
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
  message(FATAL_ERROR "Curlee supports Linux only; host system is: ${CMAKE_SYSTEM_NAME}")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/cmake")

option(CURLEE_USE_SYSTEM_Z3 "Use system-installed Z3 if available; otherwise fetch" ON)
option(CURLEE_ENABLE_FUZZING "Build fuzz targets (libFuzzer when using Clang)" OFF)

if(CURLEE_USE_SYSTEM_Z3)
  find_package(Z3 QUIET)
endif()

if(NOT Z3_FOUND)
  include(FetchContent)
  set(Z3_BUILD_LIBZ3_SHARED OFF CACHE BOOL "" FORCE)
  set(Z3_BUILD_EXECUTABLE OFF CACHE BOOL "" FORCE)
  set(Z3_BUILD_TEST_EXECUTABLES OFF CACHE BOOL "" FORCE)
  set(Z3_BUILD_PYTHON_BINDINGS OFF CACHE BOOL "" FORCE)
  set(Z3_BUILD_DOCUMENTATION OFF CACHE BOOL "" FORCE)
  # Skip Z3's git-hash/describe probes at configure time. They fork
  # git for a version stamp nobody consumes in a vendored build, and
  # they misbehave under the shallow clone requested below.
  set(Z3_INCLUDE_GIT_HASH OFF CACHE BOOL "" FORCE)
  set(Z3_INCLUDE_GIT_DESCRIBE OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(
    z3
    GIT_REPOSITORY https://github.com/Z3Prover/z3.git
    GIT_TAG z3-5.4.1
    # A full Z3 clone carries the whole upstream history and makes
    # the fallback configure take minutes. A shallow clone fetches
    # only the pinned tag.
    GIT_SHALLOW TRUE
  )
  FetchContent_MakeAvailable(z3)

  if(TARGET libz3)
    set(_curlee_z3_link_target libz3)
  elseif(TARGET z3)
    set(_curlee_z3_link_target z3)
  else()
    message(FATAL_ERROR "Z3 target not found after FetchContent")
  endif()

  # Z3's CMake does not propagate the C++ API header directory
  # (src/api/c++), which is required for <z3++.h>. Wrap the real target in an
  # imported interface target so every consumer gets both the link library and
  # the missing include directory. This is what makes the vendored build path
  # (used automatically when no system Z3 is installed) work out of the box.
  # NOTE (#247): Z3 5.x exposes its C++ header via a CMake FILE_SET
  # (cxx_headers rooted at src/api/c++), which propagates to link consumers
  # on our CMake floor (>= 3.23). The wrapper is kept anyway: it also
  # normalizes the libz3/z3 target-name difference and the system-Z3 path,
  # and removal cannot be proven here without running the vendored build.
  # The CI vendored-z3-build job owns that verification.
  add_library(Z3::Z3 INTERFACE IMPORTED)
  set_target_properties(Z3::Z3 PROPERTIES
    INTERFACE_LINK_LIBRARIES "${_curlee_z3_link_target}"
    INTERFACE_INCLUDE_DIRECTORIES "${z3_SOURCE_DIR}/src/api/c++"
  )
endif()

if(NOT TARGET Z3::Z3)
  message(FATAL_ERROR "Z3 not found: install libz3-dev or set CURLEE_USE_SYSTEM_Z3=OFF to fetch")
endif()

# Keep warnings sensible by default. You can tighten these later.
if(MSVC)
  add_compile_options(/W4)
else()
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

# Minimal placeholder target so the build system is usable immediately.
# (You can later rename this to a richer CLI target.)

# parser.cpp's pretty-printer lives in separate translation units, so any
# target that compiles the parser must carry these too. Declared once here.
set(CURLEE_PARSER_DUMPER_SOURCES
  src/parser/parser_dumper_expr.cpp
  src/parser/parser_dumper_stmt.cpp
)

# lsp_json.h declares the LSP JSON layer; its definitions live in separate
# translation units, so any target compiling the LSP code must carry these.
set(CURLEE_LSP_JSON_SOURCES
  src/lsp/lsp_json.cpp
  src/lsp/lsp_json_writer.cpp
)

set(CURLEE_PARSER_SOURCES
  src/parser/parser.cpp
  ${CURLEE_PARSER_DUMPER_SOURCES}
)

set(CURLEE_COMPILER_SOURCES
  src/cli/cli.cpp
  src/cli/trust_manifest.cpp
  src/codegen/codegen.cpp
  src/bundle/bundle.cpp
  src/bundle/registry.cpp
  src/compiler/emitter.cpp
  src/compiler/emitter_array.cpp
  src/compiler/emitter_call.cpp
  src/compiler/emitter_expr.cpp
  src/compiler/emitter_expr_freestanding.cpp
  src/compiler/emitter_function.cpp
  src/compiler/emitter_operators.cpp
  src/compiler/emitter_stmt.cpp
  src/codegen/codegen_ast_scan_box.cpp
  src/codegen/codegen_ast_scan_portio.cpp
  src/codegen/codegen_emit_box.cpp
  src/codegen/codegen_emit_expr.cpp
  src/codegen/codegen_emit_expr_call.cpp
  src/codegen/codegen_emit_expr_mem.cpp
  src/codegen/codegen_emit_function.cpp
  src/codegen/codegen_emit_helpers.cpp
  src/codegen/codegen_emit_program.cpp
  src/codegen/codegen_emit_stmt.cpp
  src/codegen/codegen_emit_types.cpp
  src/codegen/codegen_hosted.cpp
  src/diag/render.cpp
  src/interop/npy_reader.cpp
  src/interop/npy_reader_text.cpp
  src/lexer/lexer.cpp
  ${CURLEE_PARSER_SOURCES}
  src/resolver/resolver.cpp
  src/resolver/module_loader.cpp
  src/resolver/package.cpp
  src/resolver/ingest.cpp
  src/source/line_map.cpp
  src/source/source_file.cpp
  src/types/type_check.cpp
  src/verification/checker.cpp
  src/verification/ingest_float_helpers.cpp
  src/verification/trust_boundary.cpp
  src/verification/cost_model.cpp
  src/verification/ghost_unfold.cpp
  src/verification/total_expr_pred.cpp
  src/verification/predicate_lowering.cpp
  src/verification/static_effects.cpp
  src/verification/static_frames.cpp
  src/verification/static_phys_frames.cpp
  src/verification/static_touches.cpp
  src/verification/body_effects.cpp
  src/verification/contract_static_mentions.cpp
  src/verification/solver.cpp
  src/vm/vm.cpp
  src/vm/chunk_codec.cpp
)
# Compile the implementation once for the CLI and its regression executables.
add_library(curlee_compiler_objects OBJECT ${CURLEE_COMPILER_SOURCES})
target_include_directories(curlee_compiler_objects PRIVATE include)
target_link_libraries(curlee_compiler_objects PRIVATE Z3::Z3)
curlee_add_build_info(curlee_compiler_objects)
set(CURLEE_COMPILER_SOURCES $<TARGET_OBJECTS:curlee_compiler_objects>)

# Issue #334: the LSP binary and its regression executables share one
# frontend subset (LSP JSON layer plus lexer/parser/resolver/sources/types).
# Compile each subset once per configuration instead of once per executable.
# The fuzz targets keep their own sources (sanitizer flags), and the
# checker-internal/coverage subset targets keep their own arrangements.
set(CURLEE_LSP_FRONTEND_SOURCES
  src/interop/npy_reader.cpp
  src/interop/npy_reader_text.cpp
  src/lexer/lexer.cpp
  ${CURLEE_PARSER_SOURCES}
  src/resolver/resolver.cpp
  src/resolver/module_loader.cpp
  src/source/line_map.cpp
  src/source/source_file.cpp
  src/types/type_check.cpp
  src/verification/body_effects.cpp
  src/verification/checker.cpp
  src/verification/ingest_float_helpers.cpp
  src/verification/trust_boundary.cpp
  src/verification/contract_static_mentions.cpp
  src/verification/cost_model.cpp
  src/verification/ghost_unfold.cpp
  src/verification/total_expr_pred.cpp
  src/verification/predicate_lowering.cpp
  src/verification/static_effects.cpp
  src/verification/static_frames.cpp
  src/verification/static_phys_frames.cpp
  src/verification/static_touches.cpp
  src/verification/solver.cpp
)
add_library(curlee_lsp_json_objects OBJECT ${CURLEE_LSP_JSON_SOURCES})
target_include_directories(curlee_lsp_json_objects PRIVATE include)
curlee_add_build_info(curlee_lsp_json_objects)
set(CURLEE_LSP_JSON_OBJECTS $<TARGET_OBJECTS:curlee_lsp_json_objects>)
add_library(curlee_lsp_frontend_objects OBJECT ${CURLEE_LSP_FRONTEND_SOURCES})
target_include_directories(curlee_lsp_frontend_objects PRIVATE include)
curlee_add_build_info(curlee_lsp_frontend_objects)
set(CURLEE_LSP_FRONTEND_OBJECTS $<TARGET_OBJECTS:curlee_lsp_frontend_objects>)

add_executable(curlee
  src/main.cpp
  ${CURLEE_COMPILER_SOURCES}
)

target_include_directories(curlee PRIVATE include)
target_link_libraries(curlee PRIVATE Z3::Z3)
curlee_add_build_info(curlee)

install(TARGETS curlee
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

add_executable(curlee_lsp
  src/lsp/lsp.cpp
  ${CURLEE_LSP_JSON_OBJECTS}
  ${CURLEE_LSP_FRONTEND_OBJECTS}
)
target_include_directories(curlee_lsp PRIVATE include)
target_link_libraries(curlee_lsp PRIVATE Z3::Z3)
curlee_add_build_info(curlee_lsp)

install(TARGETS curlee_lsp
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

# Complete install layout (issue #388): the binaries alone are not
# enough to run check/run/build outside the source tree. Ship the
# runtime sources, the versioned standard library and the public
# headers, then fail the install loudly when any piece is missing.
install(
  DIRECTORY "${CMAKE_SOURCE_DIR}/runtime/"
  DESTINATION "${CMAKE_INSTALL_DATADIR}/curlee/runtime"
)
install(
  DIRECTORY "${CMAKE_SOURCE_DIR}/stdlib/"
  DESTINATION "${CMAKE_INSTALL_DATADIR}/curlee/stdlib"
)
install(
  DIRECTORY "${CMAKE_SOURCE_DIR}/include/"
  DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
  FILES_MATCHING PATTERN "*.h"
)
install(
  FILES
    "${CMAKE_SOURCE_DIR}/LICENSE"
    "${CMAKE_SOURCE_DIR}/NOTICE"
    "${CMAKE_SOURCE_DIR}/THIRD_PARTY_NOTICES.md"
  DESTINATION "${CMAKE_INSTALL_DOCDIR}/curlee"
)
install(SCRIPT "${CMAKE_SOURCE_DIR}/cmake/curlee_install_verify.cmake")

enable_testing()

add_test(
  NAME curlee_install_smoke
  COMMAND ${CMAKE_COMMAND}
    -Dcurlee_build_dir=${CMAKE_BINARY_DIR}
    -Dcurlee_bindir=${CMAKE_INSTALL_BINDIR}
    -Dcurlee_config=${CMAKE_BUILD_TYPE}
    -Dcurlee_source_dir=${CMAKE_SOURCE_DIR}
    -P ${CMAKE_SOURCE_DIR}/cmake/install_smoke.cmake
)

# Sad path: the install verifier must fail loudly on an incomplete
# prefix (here: a prefix that was never installed to).
add_test(
  NAME curlee_install_verify_negative
  COMMAND ${CMAKE_COMMAND}
    -DCURLEE_VERIFY_PREFIX=${CMAKE_BINARY_DIR}/install-verify-negative-prefix
    -P ${CMAKE_SOURCE_DIR}/cmake/curlee_install_verify.cmake
)
set_tests_properties(curlee_install_verify_negative PROPERTIES WILL_FAIL TRUE)

add_test(NAME curlee_help COMMAND curlee --help)

add_test(NAME curlee_no_args COMMAND curlee)
set_tests_properties(curlee_no_args PROPERTIES WILL_FAIL TRUE)

add_test(NAME curlee_missing_file COMMAND curlee lex ${CMAKE_SOURCE_DIR}/tests/fixtures/does_not_exist.cur)
set_tests_properties(curlee_missing_file PROPERTIES WILL_FAIL TRUE)

add_test(NAME curlee_lex_reads_file COMMAND curlee lex ${CMAKE_SOURCE_DIR}/tests/fixtures/hello.curlee)

add_test(
  NAME curlee_check_import_success_debug
  COMMAND ${CMAKE_COMMAND} -E env CURLEE_DEBUG_IMPORTS=1 $<TARGET_FILE:curlee> check ${CMAKE_SOURCE_DIR}/tests/fixtures/qualified_call/main.curlee
)

add_executable(curlee_line_map_tests
  tests/line_map_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_line_map_tests PRIVATE include)
target_link_libraries(curlee_line_map_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_line_map_tests)

add_test(NAME curlee_line_map_tests COMMAND curlee_line_map_tests)

add_executable(curlee_source_file_tests
  tests/source_file_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_source_file_tests PRIVATE include)
target_link_libraries(curlee_source_file_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_source_file_tests)

add_test(NAME curlee_source_file_tests COMMAND curlee_source_file_tests)

add_executable(curlee_diagnostic_golden_tests
  tests/diagnostic_golden_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_diagnostic_golden_tests PRIVATE include)
target_link_libraries(curlee_diagnostic_golden_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_diagnostic_golden_tests)

add_test(
  NAME curlee_diagnostic_golden_tests
  COMMAND curlee_diagnostic_golden_tests ${CMAKE_SOURCE_DIR}/tests/diagnostics
)

add_executable(curlee_diag_render_tests
  tests/diag_render_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_diag_render_tests PRIVATE include)
target_link_libraries(curlee_diag_render_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_diag_render_tests)

add_test(NAME curlee_diag_render_tests COMMAND curlee_diag_render_tests)

add_executable(curlee_header_smoke_tests
  tests/header_smoke_tests.cpp
)
target_include_directories(curlee_header_smoke_tests PRIVATE include)

add_test(NAME curlee_header_smoke_tests COMMAND curlee_header_smoke_tests)

add_executable(curlee_readme_claims_tests
  tests/readme_claims_tests.cpp
)

add_test(
  NAME curlee_readme_claims_tests
  COMMAND curlee_readme_claims_tests ${CMAKE_SOURCE_DIR}/README.md
)

add_executable(curlee_install_layout_tests
  tests/install_layout_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_install_layout_tests PRIVATE include src/cli)
target_link_libraries(curlee_install_layout_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_install_layout_tests)

add_test(
  NAME curlee_install_layout_tests
  COMMAND curlee_install_layout_tests ${CMAKE_SOURCE_DIR}
)

add_executable(curlee_roadmap_claims_tests
  tests/roadmap_claims_tests.cpp
)

add_test(
  NAME curlee_roadmap_claims_tests
  COMMAND curlee_roadmap_claims_tests
    ${CMAKE_SOURCE_DIR}/docs/verification-roadmap.md
)

# Issue #247: the vendored-Z3 fallback pin and its configure-time
# guards live in the top-level CMakeLists.txt. This static test fails
# closed if the pin regresses, the shallow clone is dropped, or a
# stale Z3 option is reintroduced.
add_executable(curlee_vendored_z3_pin_tests
  tests/vendored_z3_pin_tests.cpp
)

add_test(
  NAME curlee_vendored_z3_pin_tests
  COMMAND curlee_vendored_z3_pin_tests ${CMAKE_SOURCE_DIR}
)

add_executable(curlee_repo_governance_tests
  tests/repo_governance_tests.cpp
)

add_test(
  NAME curlee_repo_governance_tests
  COMMAND curlee_repo_governance_tests ${CMAKE_SOURCE_DIR}
)

# Issue #334: keep the LSP JSON/frontend subsets compiled once per
# configuration. This static test fails closed if a direct source listing
# creeps back into an executable or a rewired target loses its objects.
add_executable(curlee_build_once_per_config_tests
  tests/build_once_per_config_tests.cpp
)

add_test(
  NAME curlee_build_once_per_config_tests
  COMMAND curlee_build_once_per_config_tests ${CMAKE_SOURCE_DIR}
)

add_executable(curlee_chunk_codec_tests
  tests/chunk_codec_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_chunk_codec_tests PRIVATE include)
target_link_libraries(curlee_chunk_codec_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_chunk_codec_tests)

add_test(NAME curlee_chunk_codec_tests COMMAND curlee_chunk_codec_tests)

add_executable(curlee_cli_diagnostics_golden_tests
  tests/cli_diagnostics_golden_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_diagnostics_golden_tests PRIVATE include)
target_link_libraries(curlee_cli_diagnostics_golden_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_diagnostics_golden_tests)

# Issue #311 phase I-A robustness: no `ingest(...)` failure may abort the
# process. Directory / symlink / FIFO / unreadable-file / NUL-path cases build
# their filesystem objects in a temp tree and assert a span-precise
# non-zero-exit diagnostic. The same binary also carries the phase I-A TOCTOU
# regression, whose bounded racing harness needs threads.
find_package(Threads REQUIRED)

add_executable(curlee_ingest_robustness_tests
  tests/ingest_robustness_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_ingest_robustness_tests PRIVATE include)
target_link_libraries(curlee_ingest_robustness_tests PRIVATE Z3::Z3 Threads::Threads)
curlee_add_build_info(curlee_ingest_robustness_tests)

add_test(NAME curlee_ingest_robustness_tests COMMAND curlee_ingest_robustness_tests)
set_tests_properties(curlee_ingest_robustness_tests
                     PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR} TIMEOUT 300)

add_executable(curlee_ingest_gap_tests
  tests/ingest_gap_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_ingest_gap_tests PRIVATE include)
target_link_libraries(curlee_ingest_gap_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_ingest_gap_tests)

add_test(NAME curlee_ingest_gap_tests COMMAND curlee_ingest_gap_tests)
set_tests_properties(curlee_ingest_gap_tests
                     PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR} TIMEOUT 300)

add_executable(curlee_python_runner_fake_error
  tests/python_runner_fake_error.cpp
)

add_executable(curlee_python_runner_fake_hang
  tests/python_runner_fake_hang.cpp
)
add_test(NAME curlee_python_runner_fake_hang_smoke COMMAND cmake -E env CURLEE_TEST_SHORT_SLEEP=1 $<TARGET_FILE:curlee_python_runner_fake_hang>)

add_executable(curlee_python_runner_fake_spam
  tests/python_runner_fake_spam.cpp
)
add_test(NAME curlee_python_runner_fake_spam_smoke COMMAND cmake -E env CURLEE_TEST_SMALL_SPAM=1 $<TARGET_FILE:curlee_python_runner_fake_spam>)

add_executable(curlee_python_runner_fake_env_check
  tests/python_runner_fake_env_check.cpp
)

add_executable(curlee_python_runner_fake_sandbox_required
  tests/python_runner_fake_sandbox_required.cpp
)

add_executable(curlee_python_runner_fake_plain_fail
  tests/python_runner_fake_plain_fail.cpp
)

add_executable(curlee_python_runner_fake_error_escapes
  tests/python_runner_fake_error_escapes.cpp
)

add_executable(curlee_python_runner_fake_error_unterminated
  tests/python_runner_fake_error_unterminated.cpp
)

add_executable(curlee_python_runner_fake_close_stdout
  tests/python_runner_fake_close_stdout.cpp
)

add_executable(curlee_python_runner_fake_close_stderr
  tests/python_runner_fake_close_stderr.cpp
)

add_executable(curlee_python_runner_fake_close_stdin
  tests/python_runner_fake_close_stdin.cpp
)

add_executable(curlee_python_runner_fake_error_trailing_backslash
  tests/python_runner_fake_error_trailing_backslash.cpp
)

add_executable(curlee_bwrap_fake
  tests/bwrap_fake.cpp
)
add_test(NAME curlee_bwrap_fake_smoke COMMAND $<TARGET_FILE:curlee_bwrap_fake>)
set_tests_properties(curlee_bwrap_fake_smoke PROPERTIES WILL_FAIL TRUE)

add_test(NAME curlee_bwrap_fake_exec COMMAND $<TARGET_FILE:curlee_bwrap_fake> -- /bin/true)

add_executable(curlee_fake_exes_tests
  tests/fake_exes_tests.cpp
)

add_test(
  NAME curlee_fake_exes_tests
  COMMAND curlee_fake_exes_tests $<TARGET_FILE:curlee_bwrap_fake> $<TARGET_FILE:curlee_python_runner_fake_hang> $<TARGET_FILE:curlee_python_runner_fake_spam>
)

add_test(
  NAME curlee_cli_diagnostics_golden_tests
  COMMAND curlee_cli_diagnostics_golden_tests ${CMAKE_SOURCE_DIR}/tests/cli_diagnostics
)
set_tests_properties(curlee_cli_diagnostics_golden_tests PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

add_executable(curlee_lexer_tests
  tests/lexer_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_lexer_tests PRIVATE include)
target_link_libraries(curlee_lexer_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_lexer_tests)

add_test(NAME curlee_lexer_tests COMMAND curlee_lexer_tests)

if(CURLEE_ENABLE_FUZZING)
  add_executable(curlee_lexer_fuzz
    tests/lexer_fuzz.cpp
    src/lexer/lexer.cpp
  )
  target_include_directories(curlee_lexer_fuzz PRIVATE include)

  add_executable(curlee_parser_fuzz
    tests/parser_fuzz.cpp
    src/lexer/lexer.cpp
    ${CURLEE_PARSER_SOURCES}
  )
  target_include_directories(curlee_parser_fuzz PRIVATE include)

  add_executable(curlee_bundle_fuzz
    tests/bundle_fuzz.cpp
    src/bundle/bundle.cpp
  )
  target_include_directories(curlee_bundle_fuzz PRIVATE include)

  add_executable(curlee_chunk_codec_fuzz
    tests/chunk_codec_fuzz.cpp
    src/vm/chunk_codec.cpp
  )
  target_include_directories(curlee_chunk_codec_fuzz PRIVATE include)

  add_executable(curlee_vm_fuzz
    tests/vm_fuzz.cpp
    src/vm/vm.cpp
    src/vm/chunk_codec.cpp
  )
  target_include_directories(curlee_vm_fuzz PRIVATE include)

  add_executable(curlee_emitter_fuzz
    tests/emitter_fuzz.cpp
    src/compiler/emitter.cpp
    src/compiler/emitter_array.cpp
    src/compiler/emitter_call.cpp
    src/compiler/emitter_expr.cpp
    src/compiler/emitter_expr_freestanding.cpp
    src/compiler/emitter_function.cpp
    src/compiler/emitter_operators.cpp
    src/compiler/emitter_stmt.cpp
    src/lexer/lexer.cpp
    ${CURLEE_PARSER_SOURCES}
  )
  target_include_directories(curlee_emitter_fuzz PRIVATE include)

  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(curlee_lexer_fuzz PRIVATE -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer)
    target_link_options(curlee_lexer_fuzz PRIVATE -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer)

    target_compile_options(curlee_parser_fuzz PRIVATE -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer)
    target_link_options(curlee_parser_fuzz PRIVATE -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer)

    target_compile_options(curlee_bundle_fuzz PRIVATE -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer)
    target_link_options(curlee_bundle_fuzz PRIVATE -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer)

    target_compile_options(curlee_chunk_codec_fuzz PRIVATE -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer)
    target_link_options(curlee_chunk_codec_fuzz PRIVATE -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer)

    target_compile_options(curlee_vm_fuzz PRIVATE -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer)
    target_link_options(curlee_vm_fuzz PRIVATE -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer)

    target_compile_options(curlee_emitter_fuzz PRIVATE -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer)
    target_link_options(curlee_emitter_fuzz PRIVATE -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer)

    add_test(
      NAME curlee_lexer_fuzz_smoke
      COMMAND curlee_lexer_fuzz -seed=1 -runs=200 -max_len=4096
    )
    set_tests_properties(curlee_lexer_fuzz_smoke PROPERTIES TIMEOUT 20)

    add_test(
      NAME curlee_parser_fuzz_smoke
      COMMAND curlee_parser_fuzz -seed=1 -runs=200 -max_len=4096
    )
    set_tests_properties(curlee_parser_fuzz_smoke PROPERTIES TIMEOUT 20)

    add_test(
      NAME curlee_bundle_fuzz_smoke
      COMMAND curlee_bundle_fuzz -seed=1 -runs=200 -max_len=4096
    )
    set_tests_properties(curlee_bundle_fuzz_smoke PROPERTIES TIMEOUT 20)

    add_test(
      NAME curlee_chunk_codec_fuzz_smoke
      COMMAND curlee_chunk_codec_fuzz -seed=1 -runs=200 -max_len=4096
    )
    set_tests_properties(curlee_chunk_codec_fuzz_smoke PROPERTIES TIMEOUT 20)

    add_test(
      NAME curlee_vm_fuzz_smoke
      COMMAND curlee_vm_fuzz -seed=1 -runs=200 -max_len=4096
    )
    set_tests_properties(curlee_vm_fuzz_smoke PROPERTIES TIMEOUT 20)

    add_test(
      NAME curlee_emitter_fuzz_smoke
      COMMAND curlee_emitter_fuzz -seed=1 -runs=200 -max_len=4096
    )
    set_tests_properties(curlee_emitter_fuzz_smoke PROPERTIES TIMEOUT 20)
  else()
    target_compile_definitions(curlee_lexer_fuzz PRIVATE CURLEE_FUZZER_STANDALONE)
    target_compile_definitions(curlee_parser_fuzz PRIVATE CURLEE_FUZZER_STANDALONE)
    target_compile_definitions(curlee_bundle_fuzz PRIVATE CURLEE_FUZZER_STANDALONE)
    target_compile_definitions(curlee_chunk_codec_fuzz PRIVATE CURLEE_FUZZER_STANDALONE)
    target_compile_definitions(curlee_vm_fuzz PRIVATE CURLEE_FUZZER_STANDALONE)
    target_compile_definitions(curlee_emitter_fuzz PRIVATE CURLEE_FUZZER_STANDALONE)
  endif()
endif()

add_executable(curlee_parser_tests
  tests/parser_tests.cpp
  tests/parser_added_cases_1.cpp
  tests/parser_added_cases_2.cpp
  tests/parser_added_cases_3.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_parser_tests PRIVATE include)
target_link_libraries(curlee_parser_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_parser_tests)

add_test(NAME curlee_parser_tests COMMAND curlee_parser_tests)

add_executable(curlee_lsp_hover_golden_tests
  tests/lsp_hover_golden_tests.cpp
)

add_test(
  NAME curlee_lsp_hover_golden_tests
  COMMAND curlee_lsp_hover_golden_tests ${CMAKE_SOURCE_DIR}/tests/lsp_hover $<TARGET_FILE:curlee_lsp>
)
set_tests_properties(curlee_lsp_hover_golden_tests PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

add_executable(curlee_lsp_internal_tests
  tests/lsp_internal_tests.cpp
  ${CURLEE_LSP_JSON_OBJECTS}
  ${CURLEE_LSP_FRONTEND_OBJECTS}
)
target_include_directories(curlee_lsp_internal_tests PRIVATE include)
target_link_libraries(curlee_lsp_internal_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_lsp_internal_tests)

add_test(NAME curlee_lsp_internal_tests COMMAND curlee_lsp_internal_tests)

add_executable(curlee_lsp_internal_added_tests
  tests/lsp_internal_added_tests.cpp
  ${CURLEE_LSP_JSON_OBJECTS}
  ${CURLEE_LSP_FRONTEND_OBJECTS}
)
target_include_directories(curlee_lsp_internal_added_tests PRIVATE include)
target_link_libraries(curlee_lsp_internal_added_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_lsp_internal_added_tests)
add_test(NAME curlee_lsp_internal_added_tests COMMAND curlee_lsp_internal_added_tests)

add_executable(curlee_lsp_gap_tests
  tests/lsp_gap_tests.cpp
  ${CURLEE_LSP_JSON_OBJECTS}
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_lsp_gap_tests PRIVATE include)
target_link_libraries(curlee_lsp_gap_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_lsp_gap_tests)

add_test(NAME curlee_lsp_gap_tests COMMAND curlee_lsp_gap_tests)

add_executable(curlee_fuzz_regression_tests
  tests/fuzz_regression_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_fuzz_regression_tests PRIVATE include)
target_link_libraries(curlee_fuzz_regression_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_fuzz_regression_tests)

# Strict `.npy` reader unit tests (issue #311): exhaustive prefix truncation of
# a valid blob must fail cleanly (no partial ingest), plus the accepted/rejected
# descriptor, rank, order and payload-shape matrix.
add_executable(curlee_npy_reader_tests
  tests/npy_reader_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_npy_reader_tests PRIVATE include)
target_link_libraries(curlee_npy_reader_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_npy_reader_tests)

add_test(NAME curlee_npy_reader_tests COMMAND curlee_npy_reader_tests)

add_executable(curlee_npy_reader_cov2_tests
  tests/npy_reader_cov2_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_npy_reader_cov2_tests PRIVATE include)
target_link_libraries(curlee_npy_reader_cov2_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_npy_reader_cov2_tests)

add_test(NAME curlee_npy_reader_cov2_tests COMMAND curlee_npy_reader_cov2_tests)

add_test(
  NAME curlee_fuzz_regression_tests
  COMMAND curlee_fuzz_regression_tests ${CMAKE_SOURCE_DIR}/tests/fuzz_regressions
)

add_executable(curlee_resolver_tests
  tests/resolver_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_resolver_tests PRIVATE include)
target_link_libraries(curlee_resolver_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_resolver_tests)

add_test(NAME curlee_resolver_tests COMMAND curlee_resolver_tests)

add_executable(curlee_contract_table_tests
  tests/contract_table_tests.cpp
)
target_include_directories(curlee_contract_table_tests PRIVATE include)

add_test(NAME curlee_contract_table_tests COMMAND curlee_contract_table_tests)

add_executable(curlee_resolver_registry_tests
  tests/resolver_registry_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_resolver_registry_tests PRIVATE include)
target_link_libraries(curlee_resolver_registry_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_resolver_registry_tests)

add_test(NAME curlee_resolver_registry_tests COMMAND curlee_resolver_registry_tests)

add_executable(curlee_module_loader_tests
  tests/module_loader_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_module_loader_tests PRIVATE include)
target_link_libraries(curlee_module_loader_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_module_loader_tests)

add_test(NAME curlee_module_loader_tests COMMAND curlee_module_loader_tests)

add_executable(curlee_types_tests
  tests/types_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_types_tests PRIVATE include)
target_link_libraries(curlee_types_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_types_tests)

add_executable(curlee_types_issue390_tests
  tests/types_issue390_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_types_issue390_tests PRIVATE include)
target_link_libraries(curlee_types_issue390_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_types_issue390_tests)

add_test(NAME curlee_types_issue390_tests COMMAND curlee_types_issue390_tests)

add_executable(curlee_vm_issue390_tests
  tests/vm_issue390_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_vm_issue390_tests PRIVATE include)
target_link_libraries(curlee_vm_issue390_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_vm_issue390_tests)

add_test(NAME curlee_vm_issue390_tests COMMAND curlee_vm_issue390_tests)

add_executable(curlee_cli_check_issue390_tests
  tests/cli_check_issue390_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_check_issue390_tests PRIVATE include)
target_link_libraries(curlee_cli_check_issue390_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_check_issue390_tests)

add_test(NAME curlee_cli_check_issue390_tests COMMAND curlee_cli_check_issue390_tests)
set_tests_properties(curlee_cli_check_issue390_tests PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})


add_executable(curlee_parser_internal_tests
  tests/parser_internal_tests.cpp
  ${CURLEE_PARSER_DUMPER_SOURCES}
)
target_include_directories(curlee_parser_internal_tests PRIVATE include)
add_test(NAME curlee_parser_internal_tests COMMAND curlee_parser_internal_tests)
add_test(NAME curlee_types_tests COMMAND curlee_types_tests)

add_executable(curlee_types_extra_tests
  tests/types_extra_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_types_extra_tests PRIVATE include)
target_link_libraries(curlee_types_extra_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_types_extra_tests)
add_test(NAME curlee_types_extra_tests COMMAND curlee_types_extra_tests)

add_executable(curlee_types_extra_added_tests
  tests/types_extra_added_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_types_extra_added_tests PRIVATE include)
target_link_libraries(curlee_types_extra_added_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_types_extra_added_tests)
add_test(NAME curlee_types_extra_added_tests COMMAND curlee_types_extra_added_tests)

add_executable(curlee_types_capability_tests
  tests/types_capability_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_types_capability_tests PRIVATE include)
target_link_libraries(curlee_types_capability_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_types_capability_tests)
add_test(NAME curlee_types_capability_tests COMMAND curlee_types_capability_tests)

add_executable(curlee_training_data_tests
  tests/training_data_tests.cpp
)

add_test(
  NAME curlee_training_data_tests
  COMMAND curlee_training_data_tests ${CMAKE_SOURCE_DIR}/scripts/generate_correct_samples.py ${CMAKE_BINARY_DIR}
)

add_executable(curlee_cli_fmt_tests
  tests/cli_fmt_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_fmt_tests PRIVATE include)
target_link_libraries(curlee_cli_fmt_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_fmt_tests)

add_test(NAME curlee_cli_fmt_tests COMMAND curlee_cli_fmt_tests)

add_executable(curlee_cli_bundle_tests
  tests/cli_bundle_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_bundle_tests PRIVATE include)
target_link_libraries(curlee_cli_bundle_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_bundle_tests)

add_executable(curlee_cli_deps_lock_tests
  tests/cli_deps_lock_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_deps_lock_tests PRIVATE include)
target_link_libraries(curlee_cli_deps_lock_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_deps_lock_tests)

add_executable(curlee_cli_package_tests
  tests/cli_package_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_package_tests PRIVATE include)
target_link_libraries(curlee_cli_package_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_package_tests)

add_executable(curlee_cli_bundle_golden_tests
  tests/cli_bundle_golden_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_bundle_golden_tests PRIVATE include)
target_link_libraries(curlee_cli_bundle_golden_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_bundle_golden_tests)

add_executable(curlee_cli_version_tests
  tests/cli_version_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_version_tests PRIVATE include)
target_link_libraries(curlee_cli_version_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_version_tests)

add_test(NAME curlee_cli_version_tests COMMAND curlee_cli_version_tests)

add_executable(curlee_release_version_tests
  tests/release_version_tests.cpp
)

add_test(
  NAME curlee_release_version_tests
  COMMAND curlee_release_version_tests ${CMAKE_SOURCE_DIR}
)
set_tests_properties(curlee_release_version_tests
  PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

add_executable(curlee_cli_bad_args_tests
  tests/cli_bad_args_tests.cpp
  tests/cli_bad_args_added_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_bad_args_tests PRIVATE include)
target_link_libraries(curlee_cli_bad_args_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_bad_args_tests)

add_test(NAME curlee_cli_bad_args_tests COMMAND curlee_cli_bad_args_tests)

add_executable(curlee_cli_lex_parse_error_tests
  tests/cli_lex_parse_error_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_lex_parse_error_tests PRIVATE include)
target_link_libraries(curlee_cli_lex_parse_error_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_lex_parse_error_tests)

add_test(NAME curlee_cli_lex_parse_error_tests COMMAND curlee_cli_lex_parse_error_tests)

add_executable(curlee_cli_check_import_error_tests
  tests/cli_check_import_error_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_check_import_error_tests PRIVATE include)
target_link_libraries(curlee_cli_check_import_error_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_check_import_error_tests)

add_test(NAME curlee_cli_check_import_error_tests COMMAND curlee_cli_check_import_error_tests)

add_executable(curlee_cli_check_roadmap_milestones_tests
  tests/cli_check_roadmap_milestones_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_check_roadmap_milestones_tests PRIVATE include)
target_link_libraries(curlee_cli_check_roadmap_milestones_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_check_roadmap_milestones_tests)

add_test(NAME curlee_cli_check_roadmap_milestones_tests COMMAND curlee_cli_check_roadmap_milestones_tests)

add_executable(curlee_cli_check_import_cycle_tests
  tests/cli_check_import_cycle_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_check_import_cycle_tests PRIVATE include)
target_link_libraries(curlee_cli_check_import_cycle_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_check_import_cycle_tests)

add_test(NAME curlee_cli_check_import_cycle_tests COMMAND curlee_cli_check_import_cycle_tests)

add_executable(curlee_cli_check_import_depth_tests
  tests/cli_check_import_depth_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_check_import_depth_tests PRIVATE include)
target_link_libraries(curlee_cli_check_import_depth_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_check_import_depth_tests)

add_test(NAME curlee_cli_check_import_depth_tests COMMAND curlee_cli_check_import_depth_tests)

add_executable(curlee_cli_check_imported_main_tests
  tests/cli_check_imported_main_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_check_imported_main_tests PRIVATE include)
target_link_libraries(curlee_cli_check_imported_main_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_check_imported_main_tests)

add_test(NAME curlee_cli_check_imported_main_tests COMMAND curlee_cli_check_imported_main_tests)

add_executable(curlee_cli_check_duplicate_function_tests
  tests/cli_check_duplicate_function_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_check_duplicate_function_tests PRIVATE include)
target_link_libraries(curlee_cli_check_duplicate_function_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_check_duplicate_function_tests)

add_test(NAME curlee_cli_check_duplicate_function_tests COMMAND curlee_cli_check_duplicate_function_tests)

# Small-spot coverage close-out (gap lines in cli_impl.ipp, parser.cpp,
# predicate_lowering.cpp, checker_call_helpers.h, checker_literals.h,
# parser_dumper_stmt.cpp). Each binary is one self-contained test file.
add_executable(curlee_cli_cov_tests
  tests/cli_cov_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_cov_tests PRIVATE include)
target_link_libraries(curlee_cli_cov_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_cov_tests)
add_test(NAME curlee_cli_cov_tests COMMAND curlee_cli_cov_tests)

add_executable(curlee_parser_equiv_cov_tests
  tests/parser_equiv_cov_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_parser_equiv_cov_tests PRIVATE include)
target_link_libraries(curlee_parser_equiv_cov_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_parser_equiv_cov_tests)
add_test(NAME curlee_parser_equiv_cov_tests COMMAND curlee_parser_equiv_cov_tests)

add_executable(curlee_predicate_state_cov_tests
  tests/predicate_state_cov_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_predicate_state_cov_tests PRIVATE include)
target_link_libraries(curlee_predicate_state_cov_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_predicate_state_cov_tests)
add_test(NAME curlee_predicate_state_cov_tests COMMAND curlee_predicate_state_cov_tests)

add_executable(curlee_checker_helpers_cov_tests
  tests/checker_helpers_cov_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_checker_helpers_cov_tests PRIVATE include)
target_link_libraries(curlee_checker_helpers_cov_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_checker_helpers_cov_tests)
add_test(NAME curlee_checker_helpers_cov_tests COMMAND curlee_checker_helpers_cov_tests)

add_executable(curlee_dumper_stmt_cov_tests
  tests/dumper_stmt_cov_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_dumper_stmt_cov_tests PRIVATE include)
target_link_libraries(curlee_dumper_stmt_cov_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_dumper_stmt_cov_tests)
add_test(NAME curlee_dumper_stmt_cov_tests COMMAND curlee_dumper_stmt_cov_tests)

add_executable(curlee_verification_checker_cases_7_tests
  tests/verification_checker_cases_7.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_checker_cases_7_tests PRIVATE include)
target_link_libraries(curlee_verification_checker_cases_7_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_verification_checker_cases_7_tests)
add_test(NAME curlee_verification_checker_cases_7_tests COMMAND curlee_verification_checker_cases_7_tests)

add_executable(curlee_types_extra_cov15_tests
  tests/types_extra_cov15_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_types_extra_cov15_tests PRIVATE include)
target_link_libraries(curlee_types_extra_cov15_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_types_extra_cov15_tests)
add_test(NAME curlee_types_extra_cov15_tests COMMAND curlee_types_extra_cov15_tests)

add_executable(curlee_cli_check_strict_loops_tests
  tests/cli_check_strict_loops_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_check_strict_loops_tests PRIVATE include)
target_link_libraries(curlee_cli_check_strict_loops_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_check_strict_loops_tests)

add_test(NAME curlee_cli_check_strict_loops_tests COMMAND curlee_cli_check_strict_loops_tests)

add_executable(curlee_cli_check_strict_overflow_tests
  tests/cli_check_strict_overflow_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_check_strict_overflow_tests PRIVATE include)
target_link_libraries(curlee_cli_check_strict_overflow_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_check_strict_overflow_tests)

add_test(NAME curlee_cli_check_strict_overflow_tests COMMAND curlee_cli_check_strict_overflow_tests)

add_executable(curlee_cli_trust_manifest_tests
  tests/cli_trust_manifest_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_trust_manifest_tests PRIVATE include)
target_link_libraries(curlee_cli_trust_manifest_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_trust_manifest_tests)

add_test(NAME curlee_cli_trust_manifest_tests COMMAND curlee_cli_trust_manifest_tests)

add_executable(curlee_coverage_v112_trust_cli_tests
  tests/coverage_v112_trust_cli_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_coverage_v112_trust_cli_tests PRIVATE include)
target_link_libraries(curlee_coverage_v112_trust_cli_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_coverage_v112_trust_cli_tests)
add_test(NAME curlee_coverage_v112_trust_cli_tests COMMAND curlee_coverage_v112_trust_cli_tests)

add_executable(curlee_coverage_v112_containers_try_tests
  tests/coverage_v112_containers_try_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_coverage_v112_containers_try_tests PRIVATE include)
target_link_libraries(curlee_coverage_v112_containers_try_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_coverage_v112_containers_try_tests)
add_test(NAME curlee_coverage_v112_containers_try_tests COMMAND curlee_coverage_v112_containers_try_tests)

add_executable(curlee_trust_manifest_codec_tests
  tests/trust_manifest_codec_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_trust_manifest_codec_tests PRIVATE include)
target_link_libraries(curlee_trust_manifest_codec_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_trust_manifest_codec_tests)

add_test(NAME curlee_trust_manifest_codec_tests COMMAND curlee_trust_manifest_codec_tests)

add_executable(curlee_verification_trust_boundary_tests
  tests/verification_trust_boundary_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_trust_boundary_tests PRIVATE include)
target_link_libraries(curlee_verification_trust_boundary_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_verification_trust_boundary_tests)
add_test(NAME curlee_verification_trust_boundary_tests COMMAND curlee_verification_trust_boundary_tests)

add_executable(curlee_cli_check_strict_loops_condition_tests
  tests/cli_check_strict_loops_condition_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_check_strict_loops_condition_tests PRIVATE include)
target_link_libraries(curlee_cli_check_strict_loops_condition_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_check_strict_loops_condition_tests)

add_test(NAME curlee_cli_check_strict_loops_condition_tests
        COMMAND curlee_cli_check_strict_loops_condition_tests)

add_executable(curlee_cli_check_trunc_divmod_tests
  tests/cli_check_trunc_divmod_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_check_trunc_divmod_tests PRIVATE include)
target_link_libraries(curlee_cli_check_trunc_divmod_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_check_trunc_divmod_tests)

add_test(NAME curlee_cli_check_trunc_divmod_tests
        COMMAND curlee_cli_check_trunc_divmod_tests)

add_executable(curlee_cli_check_narrowing_tests
  tests/cli_check_narrowing_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_check_narrowing_tests PRIVATE include)
target_link_libraries(curlee_cli_check_narrowing_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_check_narrowing_tests)

add_test(NAME curlee_cli_check_narrowing_tests
        COMMAND curlee_cli_check_narrowing_tests)

add_executable(curlee_cli_build_int32_narrowing_tests
  tests/cli_build_int32_narrowing_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_build_int32_narrowing_tests PRIVATE include)
target_link_libraries(curlee_cli_build_int32_narrowing_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_build_int32_narrowing_tests)

add_test(NAME curlee_cli_build_int32_narrowing_tests
        COMMAND curlee_cli_build_int32_narrowing_tests)

add_executable(curlee_cli_check_narrowing_u64_tests
  tests/cli_check_narrowing_u64_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_check_narrowing_u64_tests PRIVATE include)
target_link_libraries(curlee_cli_check_narrowing_u64_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_check_narrowing_u64_tests)

add_test(NAME curlee_cli_check_narrowing_u64_tests
        COMMAND curlee_cli_check_narrowing_u64_tests)

add_executable(curlee_cli_check_narrowing_strict_loops_tests
  tests/cli_check_narrowing_strict_loops_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_check_narrowing_strict_loops_tests PRIVATE include)
target_link_libraries(curlee_cli_check_narrowing_strict_loops_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_check_narrowing_strict_loops_tests)

add_test(NAME curlee_cli_check_narrowing_strict_loops_tests
        COMMAND curlee_cli_check_narrowing_strict_loops_tests)

add_executable(curlee_cli_check_narrowing_strict_loops_u64_tests
  tests/cli_check_narrowing_strict_loops_u64_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_check_narrowing_strict_loops_u64_tests PRIVATE include)
target_link_libraries(curlee_cli_check_narrowing_strict_loops_u64_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_check_narrowing_strict_loops_u64_tests)

add_test(NAME curlee_cli_check_narrowing_strict_loops_u64_tests
        COMMAND curlee_cli_check_narrowing_strict_loops_u64_tests)

add_executable(curlee_cli_check_widening_tests
  tests/cli_check_widening_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_check_widening_tests PRIVATE include)
target_link_libraries(curlee_cli_check_widening_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_check_widening_tests)

add_test(NAME curlee_cli_check_widening_tests
        COMMAND curlee_cli_check_widening_tests)

add_executable(curlee_cli_check_widening_range_facts_tests
  tests/cli_check_widening_range_facts_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_check_widening_range_facts_tests PRIVATE include)
target_link_libraries(curlee_cli_check_widening_range_facts_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_check_widening_range_facts_tests)

add_test(NAME curlee_cli_check_widening_range_facts_tests
        COMMAND curlee_cli_check_widening_range_facts_tests)

add_executable(curlee_cli_check_ingest_immutable_tests
  tests/cli_check_ingest_immutable_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_check_ingest_immutable_tests PRIVATE include)
target_link_libraries(curlee_cli_check_ingest_immutable_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_check_ingest_immutable_tests)

add_test(NAME curlee_cli_check_ingest_immutable_tests
        COMMAND curlee_cli_check_ingest_immutable_tests)

add_executable(curlee_cli_check_ingest_const_tests
  tests/cli_check_ingest_const_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_check_ingest_const_tests PRIVATE include)
target_link_libraries(curlee_cli_check_ingest_const_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_check_ingest_const_tests)

add_test(NAME curlee_cli_check_ingest_const_tests
        COMMAND curlee_cli_check_ingest_const_tests)

add_executable(curlee_cli_check_ingest_bounds_tests
  tests/cli_check_ingest_bounds_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_check_ingest_bounds_tests PRIVATE include)
target_link_libraries(curlee_cli_check_ingest_bounds_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_check_ingest_bounds_tests)

add_test(NAME curlee_cli_check_ingest_bounds_tests
        COMMAND curlee_cli_check_ingest_bounds_tests)

add_executable(curlee_cli_check_ingest_float_tests
  tests/cli_check_ingest_float_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_check_ingest_float_tests PRIVATE include)
target_link_libraries(curlee_cli_check_ingest_float_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_check_ingest_float_tests)

add_test(NAME curlee_cli_check_ingest_float_tests
        COMMAND curlee_cli_check_ingest_float_tests)

add_executable(curlee_cli_check_const_scalar_tests
  tests/cli_check_const_scalar_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_check_const_scalar_tests PRIVATE include)
target_link_libraries(curlee_cli_check_const_scalar_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_check_const_scalar_tests)

add_test(NAME curlee_cli_check_const_scalar_tests
        COMMAND curlee_cli_check_const_scalar_tests)

add_executable(curlee_cli_check_const_array_tests
  tests/cli_check_const_array_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_check_const_array_tests PRIVATE include)
target_link_libraries(curlee_cli_check_const_array_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_check_const_array_tests)

add_test(NAME curlee_cli_check_const_array_tests
        COMMAND curlee_cli_check_const_array_tests)

add_executable(curlee_cli_check_static_list_tests
  tests/cli_check_static_list_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_check_static_list_tests PRIVATE include)
target_link_libraries(curlee_cli_check_static_list_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_check_static_list_tests)

add_test(NAME curlee_cli_check_static_list_tests
        COMMAND curlee_cli_check_static_list_tests)

add_executable(curlee_cli_check_issue_fixtures_tests
  tests/cli_check_issue_fixtures_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_check_issue_fixtures_tests PRIVATE include)
target_link_libraries(curlee_cli_check_issue_fixtures_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_check_issue_fixtures_tests)

add_test(NAME curlee_cli_check_issue_fixtures_tests
        COMMAND curlee_cli_check_issue_fixtures_tests)
set_tests_properties(curlee_cli_check_issue_fixtures_tests PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

add_executable(curlee_llm_few_shot_tests
  tests/cli_llm_few_shot_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_llm_few_shot_tests PRIVATE include)
target_link_libraries(curlee_llm_few_shot_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_llm_few_shot_tests)

add_test(NAME curlee_llm_few_shot_tests
        COMMAND curlee_llm_few_shot_tests ${CMAKE_SOURCE_DIR}/examples/llm-few-shot)

add_executable(curlee_examples_tests
  tests/examples_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_examples_tests PRIVATE include)
target_link_libraries(curlee_examples_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_examples_tests)

add_test(NAME curlee_examples_tests
        COMMAND curlee_examples_tests ${CMAKE_SOURCE_DIR}/examples)

add_executable(curlee_audit_tests
  tests/audit_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_audit_tests PRIVATE include)
target_link_libraries(curlee_audit_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_audit_tests)

add_test(NAME curlee_audit_tests
        COMMAND curlee_audit_tests ${CMAKE_SOURCE_DIR}/tests/audit)

add_executable(curlee_cli_divmod_guard_tests
  tests/cli_divmod_guard_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_divmod_guard_tests PRIVATE include)
target_link_libraries(curlee_cli_divmod_guard_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_divmod_guard_tests)

add_test(NAME curlee_cli_divmod_guard_tests
        COMMAND curlee_cli_divmod_guard_tests)

add_executable(curlee_contract_fixtures_tests
  tests/contract_fixtures_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_contract_fixtures_tests PRIVATE include)
target_link_libraries(curlee_contract_fixtures_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_contract_fixtures_tests)
target_compile_definitions(curlee_contract_fixtures_tests PRIVATE
  CURLEE_TEST_CONTRACTS_DIR="${CMAKE_SOURCE_DIR}/tests/contracts")

add_test(NAME curlee_contract_fixtures_tests
        COMMAND curlee_contract_fixtures_tests)

add_executable(curlee_external_proofs_tests
  tests/external_proofs_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_external_proofs_tests PRIVATE include)
target_link_libraries(curlee_external_proofs_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_external_proofs_tests)
target_compile_definitions(curlee_external_proofs_tests PRIVATE
  CURLEE_TEST_EXTERNAL_PROOFS_DIR="${CMAKE_SOURCE_DIR}/tests/external_proofs")

add_test(NAME curlee_external_proofs_tests
        COMMAND curlee_external_proofs_tests)

add_executable(curlee_cli_check_import_order_tests
  tests/cli_check_import_order_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_check_import_order_tests PRIVATE include)
target_link_libraries(curlee_cli_check_import_order_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_check_import_order_tests)

add_test(NAME curlee_cli_check_import_order_tests COMMAND curlee_cli_check_import_order_tests)

add_executable(curlee_cli_check_import_contract_tests
  tests/cli_check_import_contract_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_check_import_contract_tests PRIVATE include)
target_link_libraries(curlee_cli_check_import_contract_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_check_import_contract_tests)

add_test(NAME curlee_cli_check_import_contract_tests
  COMMAND curlee_cli_check_import_contract_tests ${CMAKE_SOURCE_DIR}/tests/fixtures/import_contracts)

add_executable(curlee_cli_check_import_path_tests
  tests/cli_check_import_path_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_check_import_path_tests PRIVATE include)
target_link_libraries(curlee_cli_check_import_path_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_check_import_path_tests)

add_test(NAME curlee_cli_check_import_path_tests COMMAND curlee_cli_check_import_path_tests)

add_test(NAME curlee_cli_bundle_tests COMMAND curlee_cli_bundle_tests)
add_test(NAME curlee_cli_deps_lock_tests COMMAND curlee_cli_deps_lock_tests)
add_test(NAME curlee_cli_package_tests COMMAND curlee_cli_package_tests)

add_test(
  NAME curlee_cli_bundle_golden_tests
  COMMAND curlee_cli_bundle_golden_tests ${CMAKE_SOURCE_DIR}/tests/cli_bundle
)
set_tests_properties(curlee_cli_bundle_golden_tests PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

add_executable(curlee_cli_fuel_tests
  tests/cli_fuel_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_fuel_tests PRIVATE include)
target_link_libraries(curlee_cli_fuel_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_fuel_tests)

add_test(NAME curlee_cli_fuel_tests COMMAND curlee_cli_fuel_tests)

add_executable(curlee_cli_run_memory_tests
  tests/cli_run_memory_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_run_memory_tests PRIVATE include)
target_link_libraries(curlee_cli_run_memory_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_run_memory_tests)

add_test(NAME curlee_cli_run_memory_tests COMMAND curlee_cli_run_memory_tests)

add_executable(curlee_cli_profile_tests
  tests/cli_profile_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_profile_tests PRIVATE include)
target_link_libraries(curlee_cli_profile_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_profile_tests)

add_test(NAME curlee_cli_profile_tests COMMAND curlee_cli_profile_tests)
# These legacy tests find fixtures relative to the working directory. Keep
# discovery valid when build/ is on another volume.
set_tests_properties(
  curlee_cli_fmt_tests curlee_cli_bad_args_tests
  curlee_cli_fuel_tests curlee_cli_run_memory_tests curlee_cli_profile_tests
  PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
)


add_executable(curlee_vm_tests
  tests/vm_tests.cpp
  tests/vm_array_guards_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_vm_tests PRIVATE include)
target_link_libraries(curlee_vm_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_vm_tests)

add_test(NAME curlee_vm_tests COMMAND curlee_vm_tests)

add_executable(curlee_vm_memory_budget_tests
  tests/vm_memory_budget_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_vm_memory_budget_tests PRIVATE include)
target_link_libraries(curlee_vm_memory_budget_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_vm_memory_budget_tests)

add_test(NAME curlee_vm_memory_budget_tests COMMAND curlee_vm_memory_budget_tests)

add_executable(curlee_vm_runner_gap_tests
  tests/vm_runner_gap_tests.cpp
)
target_include_directories(curlee_vm_runner_gap_tests PRIVATE include)

add_test(NAME curlee_vm_runner_gap_tests COMMAND curlee_vm_runner_gap_tests)

# Focused F32/F64 opcode coverage (issue #305 phase F2 review): drives the
# float opcodes through the VM API directly, because a float comparison's Bool
# result cannot be observed through the language today.
add_executable(curlee_vm_float_tests
  tests/vm_float_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_vm_float_tests PRIVATE include)
target_link_libraries(curlee_vm_float_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_vm_float_tests)

add_test(NAME curlee_vm_float_tests COMMAND curlee_vm_float_tests)

add_executable(curlee_vm_internal_io_unit_tests
  tests/vm_internal_io_unit_tests.cpp
)

target_include_directories(curlee_vm_internal_io_unit_tests PRIVATE include)

add_test(NAME curlee_vm_internal_io_unit_tests COMMAND curlee_vm_internal_io_unit_tests)

add_executable(curlee_bundle_tests
  tests/bundle_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_bundle_tests PRIVATE include)
target_link_libraries(curlee_bundle_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_bundle_tests)

add_test(NAME curlee_bundle_tests COMMAND curlee_bundle_tests)

add_executable(curlee_bundle_registry_tests
  tests/bundle_registry_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_bundle_registry_tests PRIVATE include)
target_link_libraries(curlee_bundle_registry_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_bundle_registry_tests)

add_test(NAME curlee_bundle_registry_tests COMMAND curlee_bundle_registry_tests)

add_executable(curlee_python_runner
  src/interop/python_runner_main.cpp
)

add_executable(curlee_python_runner_tests
  tests/python_runner_tests.cpp
)

add_test(
  NAME curlee_python_runner_tests
  COMMAND curlee_python_runner_tests $<TARGET_FILE:curlee_python_runner>
)

add_executable(curlee_python_runner_json_unit_tests
  tests/python_runner_json_unit_tests.cpp
)

add_test(
  NAME curlee_python_runner_json_unit_tests
  COMMAND curlee_python_runner_json_unit_tests
)

add_executable(curlee_e2e_tests
  tests/e2e_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_e2e_tests PRIVATE include)
curlee_add_build_info(curlee_e2e_tests)
target_link_libraries(curlee_e2e_tests PRIVATE Z3::Z3)

add_test(
  NAME curlee_e2e_tests
  COMMAND curlee_e2e_tests ${CMAKE_SOURCE_DIR}/tests/run ${CMAKE_SOURCE_DIR}/tests/correct_samples
)
set_tests_properties(curlee_e2e_tests PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

add_executable(curlee_compiler_tests
  tests/compiler_tests.cpp
  tests/compiler_emitter_literal_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_compiler_tests PRIVATE include)
target_link_libraries(curlee_compiler_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_compiler_tests)

add_test(NAME curlee_compiler_tests COMMAND curlee_compiler_tests)

add_executable(curlee_tensor_ir_tests
  tests/tensor_ir_tests.cpp
  src/compiler/tensor_ir.cpp
)
target_include_directories(curlee_tensor_ir_tests PRIVATE include)

add_test(NAME curlee_tensor_ir_tests COMMAND curlee_tensor_ir_tests)

add_executable(curlee_tensor_backend_tests
  tests/tensor_backend_tests.cpp
  src/compiler/tensor_backend.cpp
  src/compiler/tensor_ir.cpp
)
target_include_directories(curlee_tensor_backend_tests PRIVATE include)

add_test(NAME curlee_tensor_backend_tests COMMAND curlee_tensor_backend_tests)

add_executable(curlee_verification_tests
  tests/verification_solver_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)

add_executable(curlee_verification_solver_extra_tests
  tests/verification_solver_extra_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_solver_extra_tests PRIVATE include)
curlee_add_build_info(curlee_verification_solver_extra_tests)
target_link_libraries(curlee_verification_solver_extra_tests PRIVATE Z3::Z3)
add_test(NAME curlee_verification_solver_extra_tests COMMAND curlee_verification_solver_extra_tests)
target_include_directories(curlee_verification_tests PRIVATE include)
curlee_add_build_info(curlee_verification_tests)
target_link_libraries(curlee_verification_tests PRIVATE Z3::Z3)

add_test(NAME curlee_verification_tests COMMAND curlee_verification_tests)

add_executable(curlee_vm_control_flow_tests
  tests/vm_control_flow_tests.cpp
)
target_include_directories(curlee_vm_control_flow_tests PRIVATE include)
target_link_libraries(curlee_vm_control_flow_tests
  PRIVATE curlee_compiler_objects Z3::Z3
)
add_test(NAME curlee_vm_control_flow_tests COMMAND curlee_vm_control_flow_tests)

add_executable(curlee_vm_integer_division_tests
  tests/vm_integer_division_tests.cpp
)
target_link_libraries(curlee_vm_integer_division_tests
  PRIVATE curlee_compiler_objects Z3::Z3
)
target_include_directories(curlee_vm_integer_division_tests PRIVATE include)
add_test(NAME curlee_vm_integer_division_tests
  COMMAND curlee_vm_integer_division_tests
)

add_executable(curlee_verification_cost_model_tests
  tests/verification_cost_model_tests.cpp
  tests/verification_cost_model_cases_1.cpp
  tests/verification_cost_model_cases_2.cpp
  tests/verification_cost_model_cases_3.cpp
  tests/verification_cost_model_cases_4.cpp
)
target_include_directories(curlee_verification_cost_model_tests PRIVATE include)
target_link_libraries(curlee_verification_cost_model_tests
  PRIVATE curlee_compiler_objects Z3::Z3
)
add_test(NAME curlee_verification_cost_model_tests
  COMMAND curlee_verification_cost_model_tests
)

add_executable(curlee_verification_predicate_lowering_tests
  tests/verification_predicate_lowering_tests.cpp
  tests/verification_predicate_lowering_added_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_predicate_lowering_tests PRIVATE include)
curlee_add_build_info(curlee_verification_predicate_lowering_tests)
target_link_libraries(curlee_verification_predicate_lowering_tests PRIVATE Z3::Z3)

add_test(
  NAME curlee_verification_predicate_lowering_tests
  COMMAND curlee_verification_predicate_lowering_tests
)

# Worker B coverage (ranks 6-10): distinct test files, do not rename.
add_executable(curlee_coverage_b_types_value_tests
  tests/coverage_b_types_value_tests.cpp
)
target_include_directories(curlee_coverage_b_types_value_tests PRIVATE include)
add_test(NAME curlee_coverage_b_types_value_tests
  COMMAND curlee_coverage_b_types_value_tests)

add_executable(curlee_coverage_b_dumper_tests
  tests/coverage_b_dumper_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_coverage_b_dumper_tests PRIVATE include)
target_link_libraries(curlee_coverage_b_dumper_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_coverage_b_dumper_tests)
add_test(NAME curlee_coverage_b_dumper_tests
  COMMAND curlee_coverage_b_dumper_tests)

add_executable(curlee_coverage_b_cost_pred_tests
  tests/coverage_b_cost_pred_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_coverage_b_cost_pred_tests PRIVATE include)
curlee_add_build_info(curlee_coverage_b_cost_pred_tests)
target_link_libraries(curlee_coverage_b_cost_pred_tests PRIVATE Z3::Z3)
add_test(NAME curlee_coverage_b_cost_pred_tests
  COMMAND curlee_coverage_b_cost_pred_tests)

add_executable(curlee_coverage_r2_rest_tests
  tests/coverage_r2_rest_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_coverage_r2_rest_tests PRIVATE include)
curlee_add_build_info(curlee_coverage_r2_rest_tests)
target_link_libraries(curlee_coverage_r2_rest_tests PRIVATE Z3::Z3)
add_test(NAME curlee_coverage_r2_rest_tests
  COMMAND curlee_coverage_r2_rest_tests)

# Round-6 uncovered functions (includes checker.cpp, do not list it).
add_executable(curlee_coverage_r6_functions_tests
  tests/coverage_r6_functions_tests.cpp
  src/compiler/emitter.cpp
  src/compiler/emitter_array.cpp
  src/compiler/emitter_call.cpp
  src/compiler/emitter_expr.cpp
  src/compiler/emitter_expr_freestanding.cpp
  src/compiler/emitter_function.cpp
  src/compiler/emitter_operators.cpp
  src/compiler/emitter_stmt.cpp
  src/lexer/lexer.cpp
  ${CURLEE_PARSER_SOURCES}
  src/types/type_check.cpp
  src/verification/cost_model.cpp
  src/verification/ghost_unfold.cpp
  src/verification/total_expr_pred.cpp
  src/verification/predicate_lowering.cpp
  src/verification/static_effects.cpp
  src/verification/static_frames.cpp
  src/verification/static_phys_frames.cpp
  src/verification/static_touches.cpp
  src/verification/body_effects.cpp
  src/verification/contract_static_mentions.cpp
  src/verification/solver.cpp
  src/verification/trust_boundary.cpp
)
target_include_directories(curlee_coverage_r6_functions_tests PRIVATE include)
curlee_add_build_info(curlee_coverage_r6_functions_tests)
target_link_libraries(curlee_coverage_r6_functions_tests PRIVATE Z3::Z3)
add_test(NAME curlee_coverage_r6_functions_tests
  COMMAND curlee_coverage_r6_functions_tests)

add_executable(curlee_coverage_r6_branches_a_tests
  tests/coverage_r6_branches_a_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_coverage_r6_branches_a_tests PRIVATE include)
target_link_libraries(curlee_coverage_r6_branches_a_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_coverage_r6_branches_a_tests)
add_test(NAME curlee_coverage_r6_branches_a_tests
  COMMAND curlee_coverage_r6_branches_a_tests)

# Worker C coverage (ranks 11-15): distinct test files, do not rename.
add_executable(curlee_coverage_c_vm_helpers_tests
  tests/coverage_c_vm_helpers_tests.cpp
)
target_include_directories(curlee_coverage_c_vm_helpers_tests PRIVATE include)
add_test(NAME curlee_coverage_c_vm_helpers_tests
  COMMAND curlee_coverage_c_vm_helpers_tests)

add_executable(curlee_coverage_c_static_frames_tests
  tests/coverage_c_static_frames_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_coverage_c_static_frames_tests PRIVATE include)
target_link_libraries(curlee_coverage_c_static_frames_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_coverage_c_static_frames_tests)
add_test(NAME curlee_coverage_c_static_frames_tests
  COMMAND curlee_coverage_c_static_frames_tests)

add_executable(curlee_coverage_phys_frame_tests
  tests/coverage_phys_frame_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_coverage_phys_frame_tests PRIVATE include)
target_link_libraries(curlee_coverage_phys_frame_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_coverage_phys_frame_tests)
add_test(NAME curlee_coverage_phys_frame_tests
  COMMAND curlee_coverage_phys_frame_tests)

add_executable(curlee_coverage_c_cli_tests
  tests/coverage_c_cli_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_coverage_c_cli_tests PRIVATE include)
target_link_libraries(curlee_coverage_c_cli_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_coverage_c_cli_tests)
add_test(NAME curlee_coverage_c_cli_tests
  COMMAND curlee_coverage_c_cli_tests)
set_tests_properties(curlee_coverage_c_cli_tests
  PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

add_executable(curlee_coverage_c_ast_tests
  tests/coverage_c_ast_tests.cpp
)
target_include_directories(curlee_coverage_c_ast_tests PRIVATE include)
add_test(NAME curlee_coverage_c_ast_tests
  COMMAND curlee_coverage_c_ast_tests)

add_executable(curlee_coverage_c_bytecode_tests
  tests/coverage_c_bytecode_tests.cpp
)
target_include_directories(curlee_coverage_c_bytecode_tests PRIVATE include)
add_test(NAME curlee_coverage_c_bytecode_tests
  COMMAND curlee_coverage_c_bytecode_tests)

add_executable(curlee_verification_checker_tests
  tests/verification_checker_tests.cpp
  tests/verification_checker_cases_1.cpp
  tests/verification_checker_cases_2.cpp
  tests/verification_checker_cases_3.cpp
  tests/verification_checker_cases_4.cpp
  tests/verification_checker_cases_5.cpp
  tests/verification_checker_cases_6.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_checker_tests PRIVATE include)
curlee_add_build_info(curlee_verification_checker_tests)
target_link_libraries(curlee_verification_checker_tests PRIVATE Z3::Z3)

add_test(NAME curlee_verification_checker_tests COMMAND curlee_verification_checker_tests)

add_executable(curlee_verification_string_contracts_tests
  tests/verification_string_contracts_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_string_contracts_tests PRIVATE include)
curlee_add_build_info(curlee_verification_string_contracts_tests)
target_link_libraries(curlee_verification_string_contracts_tests PRIVATE Z3::Z3)
add_test(NAME curlee_verification_string_contracts_tests COMMAND curlee_verification_string_contracts_tests)

add_executable(curlee_verification_struct_field_contracts_tests
  tests/verification_struct_field_contracts_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_struct_field_contracts_tests PRIVATE include)
curlee_add_build_info(curlee_verification_struct_field_contracts_tests)
target_link_libraries(curlee_verification_struct_field_contracts_tests PRIVATE Z3::Z3)
add_test(NAME curlee_verification_struct_field_contracts_tests COMMAND curlee_verification_struct_field_contracts_tests)

add_executable(curlee_verification_checker_internal_tests
  tests/verification_checker_internal_tests.cpp
  src/lexer/lexer.cpp
  ${CURLEE_PARSER_SOURCES}
  src/types/type_check.cpp
  src/verification/trust_boundary.cpp
  src/verification/cost_model.cpp
  src/verification/ghost_unfold.cpp
  src/verification/total_expr_pred.cpp
  src/verification/predicate_lowering.cpp
  src/verification/static_effects.cpp
  src/verification/static_frames.cpp
  src/verification/static_phys_frames.cpp
  src/verification/static_touches.cpp
  src/verification/body_effects.cpp
  src/verification/contract_static_mentions.cpp
  src/verification/solver.cpp
)
target_include_directories(curlee_verification_checker_internal_tests PRIVATE include)
target_link_libraries(curlee_verification_checker_internal_tests PRIVATE Z3::Z3)

add_test(NAME curlee_verification_checker_internal_tests
  COMMAND curlee_verification_checker_internal_tests
)

add_executable(curlee_expected_tests
  tests/expected_scaffolding_test.cpp
)
target_include_directories(curlee_expected_tests PRIVATE include)
add_test(NAME curlee_expected_tests COMMAND curlee_expected_tests)

# --- Codegen (freestanding C) ---

add_executable(curlee_codegen_tests
  tests/codegen_tests.cpp
  tests/codegen_direct_cases_1.cpp
  tests/codegen_direct_cases_2.cpp
  tests/codegen_direct_cases_3.cpp
  tests/codegen_direct_cases_4.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_codegen_tests PRIVATE include)
target_link_libraries(curlee_codegen_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_codegen_tests)

add_test(
  NAME curlee_codegen_tests
  COMMAND curlee_codegen_tests ${CMAKE_SOURCE_DIR}/tests/codegen
)
set_tests_properties(curlee_codegen_tests PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# Hosted-exe (phase-2): CLI-level tests for
# `curlee build --target hosted-c`.
add_executable(curlee_hosted_io_tests
  tests/hosted_io_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_hosted_io_tests PRIVATE include)
target_link_libraries(curlee_hosted_io_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_hosted_io_tests)

add_test(
  NAME curlee_hosted_io_tests
  COMMAND curlee_hosted_io_tests
)
set_tests_properties(curlee_hosted_io_tests PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# Hosted-exe: unit tests for the hosted runtime's pure helpers
# (runtime/rt_hosted.c is linked in; it is outside the gcovr source
# filter, like the freestanding runtime).
add_executable(curlee_hosted_rt_tests
  tests/hosted_rt_tests.cpp
  runtime/rt_hosted.c
)
target_include_directories(curlee_hosted_rt_tests PRIVATE runtime)
curlee_add_build_info(curlee_hosted_rt_tests)

add_test(
  NAME curlee_hosted_rt_tests
  COMMAND curlee_hosted_rt_tests
)
set_tests_properties(curlee_hosted_rt_tests PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# Hosted-exe: direct `codegen_hosted_c` tests (parse-only programs plus
# the bake helpers and the allowlist predicate).
add_executable(curlee_hosted_codegen_tests
  tests/hosted_codegen_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_hosted_codegen_tests PRIVATE include)
target_link_libraries(curlee_hosted_codegen_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_hosted_codegen_tests)

add_test(
  NAME curlee_hosted_codegen_tests
  COMMAND curlee_hosted_codegen_tests
)
set_tests_properties(curlee_hosted_codegen_tests PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# Hosted-exe: extended direct `codegen_hosted_c` tests (shared-builtin
# lowering, per-target diagnostics, bake-gate edge cases, and hosted-only
# rejections). Split from curlee_hosted_codegen_tests to keep both test
# binaries within the project size budgets.
add_executable(curlee_hosted_codegen_extra_tests
  tests/hosted_codegen_extra_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_hosted_codegen_extra_tests PRIVATE include)
target_link_libraries(curlee_hosted_codegen_extra_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_hosted_codegen_extra_tests)

add_test(
  NAME curlee_hosted_codegen_extra_tests
  COMMAND curlee_hosted_codegen_extra_tests
)
set_tests_properties(curlee_hosted_codegen_extra_tests PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# Compile the emitted C for every positive codegen fixture with a freestanding
# compiler. A successful `gcc -ffreestanding -fno-builtin -nostdlib -c` is the
# primary guarantee that the emitted C is self-contained (only <stdint.h>).
# The smoke suite is ON by default; set CURLEE_ENABLE_FREESTANDING_SMOKE=OFF
# to skip (e.g. when no C compiler is installed). When ON, the configure fails
# if no freestanding C compiler can be found.
option(CURLEE_ENABLE_FREESTANDING_SMOKE "Enable freestanding C compile smoke tests" ON)

if(CURLEE_ENABLE_FREESTANDING_SMOKE)
  find_program(CURLEE_FREESTANDING_CC NAMES gcc cc)
  if(NOT CURLEE_FREESTANDING_CC)
    message(FATAL_ERROR
      "CURLEE_ENABLE_FREESTANDING_SMOKE is ON but no C compiler (gcc/cc) was "
      "found. Install one or set CURLEE_ENABLE_FREESTANDING_SMOKE=OFF.")
  endif()

  if(UNIX)
    # Read-only slice length cross-check: verifier/VM results must agree with
    # emitted native C at both optimization levels, while fixed-array
    # reference parameters retain their existing ABI.
    add_test(
      NAME curlee_slice_len_native_parity
      COMMAND ${CMAKE_COMMAND} -E env "CC=${CURLEE_FREESTANDING_CC}"
        bash ${CMAKE_SOURCE_DIR}/scripts/verify_slice_len.sh
        --binary $<TARGET_FILE:curlee>
    )
    set_tests_properties(curlee_slice_len_native_parity PROPERTIES
      WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
      TIMEOUT 120
    )

    # Shadowed fixed-array bindings must use their lexical shape in both the
    # VM and generated C, including declaration-before-initializer len().
    add_test(
      NAME curlee_slice_shadow_len_native_parity
      COMMAND ${CMAKE_COMMAND} -E env "CC=${CURLEE_FREESTANDING_CC}"
        bash ${CMAKE_SOURCE_DIR}/scripts/verify_slice_shadow_len.sh
        --binary $<TARGET_FILE:curlee>
    )
    set_tests_properties(curlee_slice_shadow_len_native_parity PROPERTIES
      WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
      TIMEOUT 120
    )

    # Box<[T]> arena parity: every contract fixture with a run result,
    # failed allocation, unsigned/U64/dynamic boxes, fragmentation and
    # native slot/byte-budget exhaustion (issues #353/#354).
    add_test(
      NAME curlee_box_arena_native_parity
      COMMAND ${CMAKE_COMMAND} -E env "CC=${CURLEE_FREESTANDING_CC}"
        bash ${CMAKE_SOURCE_DIR}/scripts/verify_box_arena.sh
        --binary $<TARGET_FILE:curlee>
    )
    set_tests_properties(curlee_box_arena_native_parity PROPERTIES
      WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
      TIMEOUT 120
    )
  endif()

  # Each smoke test writes its emitted .c into its own subdirectory to avoid
  # races when ctest runs tests in parallel.
  foreach(_fixture arith control_flow while_loop struct_fixture enum_match match_stmt phys_mem phys_param empty_union_enum forward_ref unit_empty match_unit_arms mixed_payload_enum phys_param_forward while_loop_unit multi_function extern_fn io_port unsigned_widen u64_widen array phys_read_runtime phys_write_runtime addr_of shadow_arrays extern_static ingest_u8_16 kernel_libgcc32 kernel_libgcc32_extern kernel_libgcc32_u64_only kernel_nolibgcc32 slice_readonly slice_mutable
      struct_signatures struct_array_64 struct_bool_fields enum_signatures
      box_alloc)
    set(_fixture_workdir "${CMAKE_BINARY_DIR}/codegen_smoke_${_fixture}")
    file(MAKE_DIRECTORY "${_fixture_workdir}")
    add_test(
      NAME curlee_codegen_compile_${_fixture}
      COMMAND ${CMAKE_COMMAND}
        -Dcurlee_binary=$<TARGET_FILE:curlee>
        -Dcurlee_fixture=${CMAKE_SOURCE_DIR}/tests/codegen/${_fixture}.curlee
        -Dcurlee_cc=${CURLEE_FREESTANDING_CC}
        -Dcurlee_workdir=${_fixture_workdir}
        -P ${CMAKE_SOURCE_DIR}/cmake/codegen_compile_smoke.cmake
    )
    set_tests_properties(curlee_codegen_compile_${_fixture} PROPERTIES
      WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    )
  endforeach()

  # Float codegen compile smoke (issue #305 phase F2): F32/F64 emit `float`/
  # `double`, compiled with the `curlee build --link` kernel flag set
  # (-msse2 -ffp-contract=off; the boot stub enables SSE since issue #314).
  # -ffp-contract=off pins the non-contracted IEEE arithmetic the VM's float
  # opcodes compute. Registered separately from the ${_fixture} loop above,
  # which covers the integer fixtures under the same flags.
  set(_float_workdir "${CMAKE_BINARY_DIR}/codegen_smoke_float")
  file(MAKE_DIRECTORY "${_float_workdir}")
  add_test(
    NAME curlee_codegen_compile_float
    COMMAND ${CMAKE_COMMAND}
      -Dcurlee_binary=$<TARGET_FILE:curlee>
      -Dcurlee_fixture=${CMAKE_SOURCE_DIR}/tests/codegen/float.curlee
      -Dcurlee_cc=${CURLEE_FREESTANDING_CC}
      -Dcurlee_workdir=${_float_workdir}
      -Dcurlee_extra_flags=-ffp-contract=off
      -P ${CMAKE_SOURCE_DIR}/cmake/codegen_compile_smoke.cmake
  )
  set_tests_properties(curlee_codegen_compile_float PROPERTIES
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  )

  # Float-array codegen compile smoke (issue #310): `[F64; N]`/`[F32; N]`
  # emit `double`/`float` arrays, so the emitted C compiles WITHOUT the
  # kernel boot flags, exactly like the scalar float smoke above.
  set(_float_array_workdir "${CMAKE_BINARY_DIR}/codegen_smoke_float_array")
  file(MAKE_DIRECTORY "${_float_array_workdir}")
  add_test(
    NAME curlee_codegen_compile_float_array
    COMMAND ${CMAKE_COMMAND}
      -Dcurlee_binary=$<TARGET_FILE:curlee>
      -Dcurlee_fixture=${CMAKE_SOURCE_DIR}/tests/codegen/float_array.curlee
      -Dcurlee_cc=${CURLEE_FREESTANDING_CC}
      -Dcurlee_workdir=${_float_array_workdir}
      -Dcurlee_extra_flags=-ffp-contract=off
      -P ${CMAKE_SOURCE_DIR}/cmake/codegen_compile_smoke.cmake
  )
  set_tests_properties(curlee_codegen_compile_float_array PROPERTIES
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  )

  # Extern-static handoff smoke (issue #297): a hand-written .S stub (the
  # boot.S analogue) writes a fixed value into the externally-linkable Curlee
  # static BEFORE the Curlee entry point runs; the entry point reads it back
  # via a normal function call. Proves the external-linkage emission (bare
  # global, `nm` reports ` g `), the write-before-Curlee-runs ordering, and
  # the read-back — acceptance criterion 1 + the issue's minimal fixture —
  # without qemu. Requires a C toolchain + nm.
  set(_handoff_workdir "${CMAKE_BINARY_DIR}/extern_static_handoff_smoke")
  file(MAKE_DIRECTORY "${_handoff_workdir}")
  add_test(
    NAME curlee_extern_static_handoff_smoke
    COMMAND ${CMAKE_COMMAND}
      -Dcurlee_binary=$<TARGET_FILE:curlee>
      -Dcurlee_cc=${CURLEE_FREESTANDING_CC}
      -Dcurlee_fixture=${CMAKE_SOURCE_DIR}/tests/codegen/extern_static_handoff.curlee
      -Dcurlee_stub=${CMAKE_SOURCE_DIR}/tests/freestanding/handoff_stub.S
      -Dcurlee_driver=${CMAKE_SOURCE_DIR}/tests/freestanding/handoff_driver.c
      -Dcurlee_workdir=${_handoff_workdir}
      -P ${CMAKE_SOURCE_DIR}/cmake/extern_static_handoff_smoke.cmake
  )
  set_tests_properties(curlee_extern_static_handoff_smoke PROPERTIES
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  )

  # Link-boot smoke (issue #256): `curlee build --link` must produce a bootable
  # x86-64 ELF whose entry is _start with the linker symbols present. Requires
  # objdump/readelf/nm (from binutils, which accompany the C compiler).
  set(_link_workdir "${CMAKE_BINARY_DIR}/linker_boot_smoke")
  file(MAKE_DIRECTORY "${_link_workdir}")
  add_test(
    NAME curlee_linker_boot_smoke
    COMMAND ${CMAKE_COMMAND}
      -Dcurlee_binary=$<TARGET_FILE:curlee>
      -Dcurlee_fixture=${CMAKE_SOURCE_DIR}/tests/codegen/kernel_hello.curlee
      -Dcurlee_outdir=${_link_workdir}
      -P ${CMAKE_SOURCE_DIR}/cmake/linker_boot_smoke.cmake
  )
  set_tests_properties(curlee_linker_boot_smoke PROPERTIES
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  )

  # i386 link smoke (issue #288): `curlee build --link --arch i386` auto-links
  # the bundled libgcc32 helpers for 64-bit-arithmetic kernels (no downstream
  # helper file) and the default x86_64 PVH link carries NONE of them. Skips
  # visibly when the C toolchain lacks -m32 support. Requires readelf/nm/ld.
  set(_i386_workdir "${CMAKE_BINARY_DIR}/i386_link_smoke")
  file(MAKE_DIRECTORY "${_i386_workdir}")
  add_test(
    NAME curlee_i386_link_smoke
    COMMAND ${CMAKE_COMMAND}
      -Dcurlee_binary=$<TARGET_FILE:curlee>
      -Dcurlee_fixture=${CMAKE_SOURCE_DIR}/tests/codegen/kernel_libgcc32.curlee
      -Dcurlee_fixture_u64_only=${CMAKE_SOURCE_DIR}/tests/codegen/kernel_libgcc32_u64_only.curlee
      -Dcurlee_fixture_no64=${CMAKE_SOURCE_DIR}/tests/codegen/kernel_nolibgcc32.curlee
      -Dcurlee_outdir=${_i386_workdir}
      -P ${CMAKE_SOURCE_DIR}/cmake/i386_link_smoke.cmake
  )
  set_tests_properties(curlee_i386_link_smoke PROPERTIES
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  )

  # Int->int64_t 32-bit-target cost measurement (issue #292): emit the
  # freestanding C for a verified Int loop kernel and report i386 vs
  # counterfactual-int32 .text bytes plus undefined 64-bit helper symbols.
  # Measurement only, always exits 0; skips visibly when the C toolchain
  # lacks -m32 support. Same gating as the other C-toolchain tests here.
  add_test(
    NAME curlee_measure_int64_32bit_cost
    COMMAND bash ${CMAKE_SOURCE_DIR}/scripts/measure_int64_32bit_cost.sh --binary $<TARGET_FILE:curlee>
  )
  set_tests_properties(curlee_measure_int64_32bit_cost PROPERTIES
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    TIMEOUT 180
  )

  # Freestanding CI flow (issue #257): codegen -> gcc -ffreestanding -c ->
  # link -> entry/PVH check -> qemu boot smoke (skips visibly if qemu missing).
  # Uses the same script the `freestanding` CI job runs, so local `ctest` and
  # CI stay in sync. The binary is passed explicitly so the test works in ANY
  # preset build tree (e.g. linux-debug-coverage in the coverage gate), not
  # just linux-debug.
  add_test(
    NAME curlee_freestanding_ci
    COMMAND bash ${CMAKE_SOURCE_DIR}/scripts/freestanding_ci.sh --binary $<TARGET_FILE:curlee>
  )
  set_tests_properties(curlee_freestanding_ci PROPERTIES
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  )

  # Truncating `/`/`%` cross-check (issue #270 follow-up): the verifier's
  # proof, the VM and the compiled-and-executed emitted C must agree across
  # a table of Int sign/magnitude combinations. Needs a host `cc`, hence
  # gated the same as the other C-toolchain-dependent tests in this block.
  add_test(
    NAME curlee_verify_trunc_divmod
    COMMAND bash ${CMAKE_SOURCE_DIR}/scripts/verify_trunc_divmod.sh --binary $<TARGET_FILE:curlee>
  )
  set_tests_properties(curlee_verify_trunc_divmod PROPERTIES
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  )

  # Narrowing-store cross-check: the verifier's proof, the VM and the
  # compiled-and-executed emitted C must agree on every accepted
  # proven-in-range U8/U16/U32/U64 store. Same gating as the other
  # C-toolchain-dependent tests in this block (needs a host `cc`).
  add_test(
    NAME curlee_verify_narrowing
    COMMAND bash ${CMAKE_SOURCE_DIR}/scripts/verify_narrowing.sh --binary $<TARGET_FILE:curlee>
  )
  set_tests_properties(curlee_verify_narrowing PROPERTIES
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  )

  # The real use case for `const` array list literals (the NES master
  # palette): the verifier's proof, the VM, and the compiled-and-
  # executed emitted C must all agree on every one of its 64 entries.
  # Same gating as the other C-toolchain-dependent tests in this block.
  add_test(
    NAME curlee_verify_nes_palette
    COMMAND bash ${CMAKE_SOURCE_DIR}/scripts/verify_nes_palette.sh --binary $<TARGET_FILE:curlee>
  )
  set_tests_properties(curlee_verify_nes_palette PROPERTIES
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  )

  # By-reference array parameters: `clear(buf: &mut [U8; N], c:
  # U8)` on a static framebuffer proves its own loop's bounds obligation
  # with no runtime guard under `--strict-loops`, and the write through
  # `&mut` is visible to the caller with the verifier's proof, the VM, and
  # the compiled-and-executed emitted C all agreeing. Same gating as the
  # other C-toolchain-dependent tests in this block (needs a host `cc`).
  add_test(
    NAME curlee_verify_ref_array
    COMMAND bash ${CMAKE_SOURCE_DIR}/scripts/verify_ref_array.sh --binary $<TARGET_FILE:curlee>
  )
  set_tests_properties(curlee_verify_ref_array PROPERTIES
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  )

  # The language features used together (tests/stack/*.curlee): `for`,
  # `break`/`continue`, `else if`, `const` tables, by-reference array
  # parameters of scalars and structs, narrowing stores and plain blocks.
  # Each program's leading comments say whether it must prove under
  # `--strict-loops`, be rejected, carry a runtime guard or trap; accepted
  # programs must give the same result in the VM and the compiled C. Same
  # gating as the other C-toolchain-dependent tests in this block (needs a
  # host `cc`).
  add_test(
    NAME curlee_verify_stack_interactions
    COMMAND bash ${CMAKE_SOURCE_DIR}/scripts/verify_stack_interactions.sh --binary $<TARGET_FILE:curlee>
  )
  set_tests_properties(curlee_verify_stack_interactions PROPERTIES
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  )
endif()

add_test(
  NAME curlee_verify_contract_safety
  COMMAND bash ${CMAKE_SOURCE_DIR}/scripts/verify_contract_safety.sh --binary $<TARGET_FILE:curlee>
)
set_tests_properties(curlee_verify_contract_safety PROPERTIES
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
)

add_test(
  NAME curlee_verify_irq_snn_guard
  COMMAND bash ${CMAKE_SOURCE_DIR}/scripts/verify_irq_snn_guard.sh
          --binary $<TARGET_FILE:curlee>
          --corpus ${CMAKE_SOURCE_DIR}/tests/fixtures/downstream/joe_kernel
)
set_tests_properties(curlee_verify_irq_snn_guard PROPERTIES
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  TIMEOUT 120
)

add_test(
  NAME curlee_verified_snn_proof
  COMMAND bash ${CMAKE_SOURCE_DIR}/scripts/run_r2_verified_snn_proof.sh
          --binary $<TARGET_FILE:curlee>
          --example ${CMAKE_SOURCE_DIR}/examples/verified_snn_guard
)
set_tests_properties(curlee_verified_snn_proof PROPERTIES
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  TIMEOUT 120
)

# --- Freestanding runtime (runtime/rt.c + runtime/rt.h) ---

# Object library so generated freestanding C can link the runtime together
# with the same flags as generated code. Built -ffreestanding -fno-builtin
# -nostdlib so rt.c never accidentally depends on libc; consumers add this
# target to their link line.
add_library(curlee_rt OBJECT
  runtime/rt.c
)
target_include_directories(curlee_rt PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/runtime
)
target_compile_options(curlee_rt PRIVATE
  -ffreestanding
  -fno-builtin
  -nostdlib
  -Wall
  -Wextra
  -Wpedantic
)

# --- Hosted runtime (runtime/rt_hosted.c + runtime/rt_hosted.h) ---
#
# Object library for generated hosted C. Built with a normal hosted
# toolchain (no -ffreestanding, no -nostdlib): rt_hosted.c requires libc
# (stdio/stdlib) by design — curlee_panic reports on stderr and exits,
# process exit codes carry program results. Consumers link this with a
# plain `cc` invocation (see cmake/hosted_link_smoke.cmake, which pins
# that link shape); no boot stub or linker script is used.
add_library(curlee_rt_hosted OBJECT
  runtime/rt_hosted.c
)
target_include_directories(curlee_rt_hosted PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/runtime
)
target_compile_options(curlee_rt_hosted PRIVATE
  -Wall
  -Wextra
  -Wpedantic
)

# Host-visible unit tests for the mem builtins. Compile rt.c into the test
# binary (via curlee_rt) and call the same functions the freestanding image
# links. -fno-builtin keeps the compiler from constant-folding the calls.
add_executable(curlee_runtime_mem_tests
  tests/runtime_mem_tests.cpp
)
target_include_directories(curlee_runtime_mem_tests PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/runtime
)
target_link_libraries(curlee_runtime_mem_tests PRIVATE curlee_rt)
target_compile_options(curlee_runtime_mem_tests PRIVATE -fno-builtin)
add_test(NAME curlee_runtime_mem_tests COMMAND curlee_runtime_mem_tests)

# Host-visible unit tests for the bundled 32-bit libgcc-ABI helpers
# (runtime/libgcc32_helpers.c, issue #288). The helpers are compiled into the
# x86-64 test binary and cross-checked against native 64-bit arithmetic over
# the edge-case vectors the issue's verification plan lists (divide by zero,
# negative operands, shift counts >= 32/64, the two-divl single-word-divisor
# path). -fno-builtin keeps the compiler from constant-folding the calls.
add_executable(curlee_libgcc32_helpers_tests
  tests/libgcc32_helpers_tests.cpp
  runtime/libgcc32_helpers.c
)
target_include_directories(curlee_libgcc32_helpers_tests PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/runtime
)
target_compile_options(curlee_libgcc32_helpers_tests PRIVATE -fno-builtin)
add_test(NAME curlee_libgcc32_helpers_tests COMMAND curlee_libgcc32_helpers_tests)

# Freestanding compile-smoke: rt.c compiles with
# `gcc -ffreestanding -fno-builtin -nostdlib -c -Wall -Wextra -Wpedantic
# -Werror`, rt.h includes cleanly from generated C, a tiny kernel links with
# -nostdlib without defining putc (weak default), a strong override wins, and
# the `cli; hlt` sequence is present in the disassembly.
if(CURLEE_ENABLE_FREESTANDING_SMOKE)
  set(_rt_smoke_workdir "${CMAKE_BINARY_DIR}/rt_smoke")
  file(MAKE_DIRECTORY "${_rt_smoke_workdir}")
  add_test(
    NAME curlee_rt_compile_smoke
    COMMAND ${CMAKE_COMMAND}
      -Dcurlee_cc=${CURLEE_FREESTANDING_CC}
      -Dcurlee_rt_dir=${CMAKE_CURRENT_SOURCE_DIR}/runtime
      -Dcurlee_workdir=${_rt_smoke_workdir}
      -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/rt_compile_smoke.cmake
  )
  set_tests_properties(curlee_rt_compile_smoke PROPERTIES
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  )

  # Hosted link-and-execute smoke: rt_hosted.c compiles with a plain hosted
  # cc, rt_hosted.h includes from C and C++, a hosted executable links with
  # a normal cc link (no -nostdlib, no boot stub, no linker script), runs to
  # exit 0 with the exact expected stdout, and the panic path reports on
  # stderr with a non-zero exit.
  set(_hosted_smoke_workdir "${CMAKE_BINARY_DIR}/hosted_link_smoke")
  file(MAKE_DIRECTORY "${_hosted_smoke_workdir}")
  add_test(
    NAME curlee_hosted_link_smoke
    COMMAND ${CMAKE_COMMAND}
      -Dcurlee_cc=${CURLEE_FREESTANDING_CC}
      -Dcurlee_rt_dir=${CMAKE_CURRENT_SOURCE_DIR}/runtime
      -Dcurlee_workdir=${_hosted_smoke_workdir}
      -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/hosted_link_smoke.cmake
  )
  set_tests_properties(curlee_hosted_link_smoke PROPERTIES
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  )
endif()

# Wave-8 coverage extraction: wave-added test blocks relocated from
# ratchet-capped suites into standalone executables (each <=400 lines,
# functions <=60 loc / complexity <=15, lines <=79 cols).
add_executable(curlee_cli_bad_args_cov2_tests
  tests/cli_bad_args_cov2_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_bad_args_cov2_tests PRIVATE include)
target_link_libraries(curlee_cli_bad_args_cov2_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_bad_args_cov2_tests)

add_test(NAME curlee_cli_bad_args_cov2_tests COMMAND curlee_cli_bad_args_cov2_tests)

add_executable(curlee_cli_bad_args_cov3_tests
  tests/cli_bad_args_cov3_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_bad_args_cov3_tests PRIVATE include)
target_link_libraries(curlee_cli_bad_args_cov3_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_bad_args_cov3_tests)

add_test(NAME curlee_cli_bad_args_cov3_tests COMMAND curlee_cli_bad_args_cov3_tests)

add_executable(curlee_cli_bad_args_cov4_tests
  tests/cli_bad_args_cov4_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_bad_args_cov4_tests PRIVATE include)
target_link_libraries(curlee_cli_bad_args_cov4_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_bad_args_cov4_tests)

add_test(NAME curlee_cli_bad_args_cov4_tests COMMAND curlee_cli_bad_args_cov4_tests)

# Hosted-exe: `curlee build --target hosted-c|hosted-exe` CLI plumbing,
# hosted --link routing, and build-time --cap/--seed validation.
add_executable(curlee_cli_build_hosted_tests
  tests/cli_build_hosted_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_build_hosted_tests PRIVATE include)
target_link_libraries(curlee_cli_build_hosted_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_build_hosted_tests)

add_test(NAME curlee_cli_build_hosted_tests COMMAND curlee_cli_build_hosted_tests)
set_tests_properties(curlee_cli_build_hosted_tests
  PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
)

# Hosted-exe: end-to-end `--target hosted-exe --link` tests (native link,
# execution, scratch cleanup, and failure paths).
add_executable(curlee_cli_build_hosted_exe_tests
  tests/cli_build_hosted_exe_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_build_hosted_exe_tests PRIVATE include)
target_link_libraries(curlee_cli_build_hosted_exe_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_build_hosted_exe_tests)

add_test(NAME curlee_cli_build_hosted_exe_tests COMMAND curlee_cli_build_hosted_exe_tests)
set_tests_properties(curlee_cli_build_hosted_exe_tests
  PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
)

add_executable(curlee_cli_bad_args_cov5_tests
  tests/cli_bad_args_cov5_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_bad_args_cov5_tests PRIVATE include)
target_link_libraries(curlee_cli_bad_args_cov5_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_bad_args_cov5_tests)

add_test(NAME curlee_cli_bad_args_cov5_tests COMMAND curlee_cli_bad_args_cov5_tests)

add_executable(curlee_cli_bad_args_cov6_tests
  tests/cli_bad_args_cov6_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_bad_args_cov6_tests PRIVATE include)
target_link_libraries(curlee_cli_bad_args_cov6_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_bad_args_cov6_tests)

add_test(NAME curlee_cli_bad_args_cov6_tests COMMAND curlee_cli_bad_args_cov6_tests)

add_executable(curlee_cli_bundle_cov2_tests
  tests/cli_bundle_cov2_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_bundle_cov2_tests PRIVATE include)
target_link_libraries(curlee_cli_bundle_cov2_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_bundle_cov2_tests)

add_test(NAME curlee_cli_bundle_cov2_tests COMMAND curlee_cli_bundle_cov2_tests)

add_executable(curlee_cli_bundle_registry_tests
  tests/cli_bundle_registry_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_bundle_registry_tests PRIVATE include)
target_link_libraries(curlee_cli_bundle_registry_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_bundle_registry_tests)

add_test(NAME curlee_cli_bundle_registry_tests COMMAND curlee_cli_bundle_registry_tests)

add_executable(curlee_cli_check_duplicate_function_cov2_tests
  tests/cli_check_duplicate_function_cov2_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_check_duplicate_function_cov2_tests PRIVATE include)
target_link_libraries(curlee_cli_check_duplicate_function_cov2_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_check_duplicate_function_cov2_tests)

add_test(NAME curlee_cli_check_duplicate_function_cov2_tests COMMAND curlee_cli_check_duplicate_function_cov2_tests)

add_executable(curlee_cli_check_strict_loops_cov2_tests
  tests/cli_check_strict_loops_cov2_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_check_strict_loops_cov2_tests PRIVATE include)
target_link_libraries(curlee_cli_check_strict_loops_cov2_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_check_strict_loops_cov2_tests)

add_test(NAME curlee_cli_check_strict_loops_cov2_tests COMMAND curlee_cli_check_strict_loops_cov2_tests)

add_executable(curlee_cli_deps_lock_cov2_tests
  tests/cli_deps_lock_cov2_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_deps_lock_cov2_tests PRIVATE include)
target_link_libraries(curlee_cli_deps_lock_cov2_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_deps_lock_cov2_tests)

add_test(NAME curlee_cli_deps_lock_cov2_tests COMMAND curlee_cli_deps_lock_cov2_tests)

add_executable(curlee_cli_fuel_cov2_tests
  tests/cli_fuel_cov2_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_fuel_cov2_tests PRIVATE include)
target_link_libraries(curlee_cli_fuel_cov2_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_fuel_cov2_tests)

add_test(NAME curlee_cli_fuel_cov2_tests COMMAND curlee_cli_fuel_cov2_tests)

add_executable(curlee_cli_lex_parse_error_cov2_tests
  tests/cli_lex_parse_error_cov2_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_lex_parse_error_cov2_tests PRIVATE include)
target_link_libraries(curlee_cli_lex_parse_error_cov2_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_lex_parse_error_cov2_tests)

add_test(NAME curlee_cli_lex_parse_error_cov2_tests COMMAND curlee_cli_lex_parse_error_cov2_tests)

add_executable(curlee_cli_profile_cov2_tests
  tests/cli_profile_cov2_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_profile_cov2_tests PRIVATE include)
target_link_libraries(curlee_cli_profile_cov2_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_profile_cov2_tests)

add_test(NAME curlee_cli_profile_cov2_tests COMMAND curlee_cli_profile_cov2_tests)

add_executable(curlee_cli_version_cov2_tests
  tests/cli_version_cov2_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_cli_version_cov2_tests PRIVATE include)
target_link_libraries(curlee_cli_version_cov2_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_cli_version_cov2_tests)

add_test(NAME curlee_cli_version_cov2_tests COMMAND curlee_cli_version_cov2_tests)

add_executable(curlee_codegen_cov2_tests
  tests/codegen_cov2_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_codegen_cov2_tests PRIVATE include)
target_link_libraries(curlee_codegen_cov2_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_codegen_cov2_tests)

add_test(
  NAME curlee_codegen_cov2_tests
  COMMAND curlee_codegen_cov2_tests ${CMAKE_SOURCE_DIR}/tests/codegen
)
set_tests_properties(curlee_codegen_cov2_tests PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

add_executable(curlee_codegen_cov3_tests
  tests/codegen_cov3_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_codegen_cov3_tests PRIVATE include)
target_link_libraries(curlee_codegen_cov3_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_codegen_cov3_tests)

add_test(
  NAME curlee_codegen_cov3_tests
  COMMAND curlee_codegen_cov3_tests ${CMAKE_SOURCE_DIR}/tests/codegen
)
set_tests_properties(curlee_codegen_cov3_tests PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

add_executable(curlee_codegen_cov4_tests
  tests/codegen_cov4_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_codegen_cov4_tests PRIVATE include)
target_link_libraries(curlee_codegen_cov4_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_codegen_cov4_tests)

add_test(
  NAME curlee_codegen_cov4_tests
  COMMAND curlee_codegen_cov4_tests ${CMAKE_SOURCE_DIR}/tests/codegen
)
set_tests_properties(curlee_codegen_cov4_tests PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

add_executable(curlee_codegen_cov5_tests
  tests/codegen_cov5_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_codegen_cov5_tests PRIVATE include)
target_link_libraries(curlee_codegen_cov5_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_codegen_cov5_tests)

add_test(
  NAME curlee_codegen_cov5_tests
  COMMAND curlee_codegen_cov5_tests ${CMAKE_SOURCE_DIR}/tests/codegen
)
set_tests_properties(curlee_codegen_cov5_tests PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

add_executable(curlee_codegen_cov6_tests
  tests/codegen_cov6_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_codegen_cov6_tests PRIVATE include)
target_link_libraries(curlee_codegen_cov6_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_codegen_cov6_tests)

add_test(
  NAME curlee_codegen_cov6_tests
  COMMAND curlee_codegen_cov6_tests ${CMAKE_SOURCE_DIR}/tests/codegen
)
set_tests_properties(curlee_codegen_cov6_tests PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

add_executable(curlee_codegen_cov7_tests
  tests/codegen_cov7_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_codegen_cov7_tests PRIVATE include)
target_link_libraries(curlee_codegen_cov7_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_codegen_cov7_tests)

add_test(
  NAME curlee_codegen_cov7_tests
  COMMAND curlee_codegen_cov7_tests ${CMAKE_SOURCE_DIR}/tests/codegen
)
set_tests_properties(curlee_codegen_cov7_tests PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

add_executable(curlee_codegen_cov8_tests
  tests/codegen_cov8_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_codegen_cov8_tests PRIVATE include)
target_link_libraries(curlee_codegen_cov8_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_codegen_cov8_tests)

add_test(
  NAME curlee_codegen_cov8_tests
  COMMAND curlee_codegen_cov8_tests ${CMAKE_SOURCE_DIR}/tests/codegen
)
set_tests_properties(curlee_codegen_cov8_tests PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

add_executable(curlee_codegen_cov9_tests
  tests/codegen_cov9_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_codegen_cov9_tests PRIVATE include)
target_link_libraries(curlee_codegen_cov9_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_codegen_cov9_tests)

add_test(
  NAME curlee_codegen_cov9_tests
  COMMAND curlee_codegen_cov9_tests ${CMAKE_SOURCE_DIR}/tests/codegen
)
set_tests_properties(curlee_codegen_cov9_tests PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

add_executable(curlee_codegen_cov10_tests
  tests/codegen_cov10_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_codegen_cov10_tests PRIVATE include)
target_link_libraries(curlee_codegen_cov10_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_codegen_cov10_tests)

add_test(
  NAME curlee_codegen_cov10_tests
  COMMAND curlee_codegen_cov10_tests ${CMAKE_SOURCE_DIR}/tests/codegen
)
set_tests_properties(curlee_codegen_cov10_tests PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

add_executable(curlee_codegen_cov11_tests
  tests/codegen_cov11_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_codegen_cov11_tests PRIVATE include)
target_link_libraries(curlee_codegen_cov11_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_codegen_cov11_tests)

add_test(
  NAME curlee_codegen_cov11_tests
  COMMAND curlee_codegen_cov11_tests ${CMAKE_SOURCE_DIR}/tests/codegen
)
set_tests_properties(curlee_codegen_cov11_tests PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

add_executable(curlee_compiler_cov2_tests
  tests/compiler_cov2_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_compiler_cov2_tests PRIVATE include)
target_link_libraries(curlee_compiler_cov2_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_compiler_cov2_tests)

add_test(NAME curlee_compiler_cov2_tests COMMAND curlee_compiler_cov2_tests)

add_executable(curlee_compiler_cov3_tests
  tests/compiler_cov3_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_compiler_cov3_tests PRIVATE include)
target_link_libraries(curlee_compiler_cov3_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_compiler_cov3_tests)

add_test(NAME curlee_compiler_cov3_tests COMMAND curlee_compiler_cov3_tests)

add_executable(curlee_compiler_cov4_tests
  tests/compiler_cov4_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_compiler_cov4_tests PRIVATE include)
target_link_libraries(curlee_compiler_cov4_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_compiler_cov4_tests)

add_test(NAME curlee_compiler_cov4_tests COMMAND curlee_compiler_cov4_tests)

add_executable(curlee_compiler_cov5_tests
  tests/compiler_cov5_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_compiler_cov5_tests PRIVATE include)
target_link_libraries(curlee_compiler_cov5_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_compiler_cov5_tests)

add_test(NAME curlee_compiler_cov5_tests COMMAND curlee_compiler_cov5_tests)

add_executable(curlee_compiler_cov6_tests
  tests/compiler_cov6_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_compiler_cov6_tests PRIVATE include)
target_link_libraries(curlee_compiler_cov6_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_compiler_cov6_tests)

add_test(NAME curlee_compiler_cov6_tests COMMAND curlee_compiler_cov6_tests)

add_executable(curlee_compiler_cov7_tests
  tests/compiler_cov7_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_compiler_cov7_tests PRIVATE include)
target_link_libraries(curlee_compiler_cov7_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_compiler_cov7_tests)

add_test(NAME curlee_compiler_cov7_tests COMMAND curlee_compiler_cov7_tests)
add_executable(curlee_compiler_cov8_tests
  tests/compiler_cov8_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_compiler_cov8_tests PRIVATE include)
target_link_libraries(curlee_compiler_cov8_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_compiler_cov8_tests)

add_test(NAME curlee_compiler_cov8_tests COMMAND curlee_compiler_cov8_tests)

add_executable(curlee_compiler_cov9_tests
  tests/compiler_cov9_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_compiler_cov9_tests PRIVATE include)
target_link_libraries(curlee_compiler_cov9_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_compiler_cov9_tests)

add_test(NAME curlee_compiler_cov9_tests COMMAND curlee_compiler_cov9_tests)

add_executable(curlee_compiler_cov10_tests
  tests/compiler_cov10_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_compiler_cov10_tests PRIVATE include)
target_link_libraries(curlee_compiler_cov10_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_compiler_cov10_tests)

add_test(NAME curlee_compiler_cov10_tests COMMAND curlee_compiler_cov10_tests)

add_executable(curlee_parser_cov2_tests
  tests/parser_cov2_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_parser_cov2_tests PRIVATE include)
target_link_libraries(curlee_parser_cov2_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_parser_cov2_tests)

add_test(NAME curlee_parser_cov2_tests COMMAND curlee_parser_cov2_tests)

add_executable(curlee_coverage_r8_parser_tests
  tests/coverage_r8_parser_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_coverage_r8_parser_tests PRIVATE include)
target_link_libraries(curlee_coverage_r8_parser_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_coverage_r8_parser_tests)
add_test(NAME curlee_coverage_r8_parser_tests COMMAND curlee_coverage_r8_parser_tests)

add_executable(curlee_coverage_r10_parser_lexer_tests
  tests/coverage_r10_parser_lexer_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_coverage_r10_parser_lexer_tests PRIVATE include)
target_link_libraries(curlee_coverage_r10_parser_lexer_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_coverage_r10_parser_lexer_tests)
add_test(NAME curlee_coverage_r10_parser_lexer_tests COMMAND curlee_coverage_r10_parser_lexer_tests)

add_executable(curlee_ast_walk_cov_tests
  tests/ast_walk_cov_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_ast_walk_cov_tests PRIVATE include)
target_link_libraries(curlee_ast_walk_cov_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_ast_walk_cov_tests)
add_test(NAME curlee_ast_walk_cov_tests COMMAND curlee_ast_walk_cov_tests)

add_executable(curlee_parser_cov3_tests
  tests/parser_cov3_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_parser_cov3_tests PRIVATE include)
target_link_libraries(curlee_parser_cov3_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_parser_cov3_tests)

add_test(NAME curlee_parser_cov3_tests COMMAND curlee_parser_cov3_tests)

add_executable(curlee_parser_cov4_tests
  tests/parser_cov4_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_parser_cov4_tests PRIVATE include)
target_link_libraries(curlee_parser_cov4_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_parser_cov4_tests)

add_test(NAME curlee_parser_cov4_tests COMMAND curlee_parser_cov4_tests)

add_executable(curlee_parser_cov5_tests
  tests/parser_cov5_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_parser_cov5_tests PRIVATE include)
target_link_libraries(curlee_parser_cov5_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_parser_cov5_tests)

add_test(NAME curlee_parser_cov5_tests COMMAND curlee_parser_cov5_tests)
add_executable(curlee_parser_cov6_tests
  tests/parser_cov6_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_parser_cov6_tests PRIVATE include)
target_link_libraries(curlee_parser_cov6_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_parser_cov6_tests)

add_test(NAME curlee_parser_cov6_tests COMMAND curlee_parser_cov6_tests)

add_executable(curlee_parser_cov7_tests
  tests/parser_cov7_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_parser_cov7_tests PRIVATE include)
target_link_libraries(curlee_parser_cov7_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_parser_cov7_tests)

add_test(NAME curlee_parser_cov7_tests COMMAND curlee_parser_cov7_tests)

add_executable(curlee_parser_cov8_tests
  tests/parser_cov8_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_parser_cov8_tests PRIVATE include)
target_link_libraries(curlee_parser_cov8_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_parser_cov8_tests)

add_test(NAME curlee_parser_cov8_tests COMMAND curlee_parser_cov8_tests)

add_executable(curlee_parser_cov9_tests
  tests/parser_cov9_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_parser_cov9_tests PRIVATE include)
target_link_libraries(curlee_parser_cov9_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_parser_cov9_tests)

add_test(NAME curlee_parser_cov9_tests COMMAND curlee_parser_cov9_tests)

add_executable(curlee_parser_cov10_tests
  tests/parser_cov10_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_parser_cov10_tests PRIVATE include)
target_link_libraries(curlee_parser_cov10_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_parser_cov10_tests)

add_executable(curlee_parser_cov11_tests
  tests/parser_cov11_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_parser_cov11_tests PRIVATE include)
target_link_libraries(curlee_parser_cov11_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_parser_cov11_tests)

add_test(NAME curlee_parser_cov11_tests COMMAND curlee_parser_cov11_tests)

add_executable(curlee_parser_cov12_tests
  tests/parser_cov12_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_parser_cov12_tests PRIVATE include)
target_link_libraries(curlee_parser_cov12_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_parser_cov12_tests)

add_test(NAME curlee_parser_cov12_tests COMMAND curlee_parser_cov12_tests)

add_executable(curlee_parser_cov13_tests
  tests/parser_cov13_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_parser_cov13_tests PRIVATE include)
target_link_libraries(curlee_parser_cov13_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_parser_cov13_tests)

add_test(NAME curlee_parser_cov13_tests COMMAND curlee_parser_cov13_tests)

add_test(NAME curlee_parser_cov10_tests COMMAND curlee_parser_cov10_tests)

add_executable(curlee_types_extra_cov2_tests
  tests/types_extra_cov2_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_types_extra_cov2_tests PRIVATE include)
target_link_libraries(curlee_types_extra_cov2_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_types_extra_cov2_tests)

add_test(NAME curlee_types_extra_cov2_tests COMMAND curlee_types_extra_cov2_tests)

add_executable(curlee_types_extra_cov3_tests
  tests/types_extra_cov3_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_types_extra_cov3_tests PRIVATE include)
target_link_libraries(curlee_types_extra_cov3_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_types_extra_cov3_tests)

add_test(NAME curlee_types_extra_cov3_tests COMMAND curlee_types_extra_cov3_tests)

add_executable(curlee_types_extra_cov4_tests
  tests/types_extra_cov4_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_types_extra_cov4_tests PRIVATE include)
target_link_libraries(curlee_types_extra_cov4_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_types_extra_cov4_tests)

add_test(NAME curlee_types_extra_cov4_tests COMMAND curlee_types_extra_cov4_tests)

add_executable(curlee_types_extra_cov5_tests
  tests/types_extra_cov5_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_types_extra_cov5_tests PRIVATE include)
target_link_libraries(curlee_types_extra_cov5_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_types_extra_cov5_tests)

add_test(NAME curlee_types_extra_cov5_tests COMMAND curlee_types_extra_cov5_tests)

add_executable(curlee_types_extra_cov6_tests
  tests/types_extra_cov6_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_types_extra_cov6_tests PRIVATE include)
target_link_libraries(curlee_types_extra_cov6_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_types_extra_cov6_tests)

add_test(NAME curlee_types_extra_cov6_tests COMMAND curlee_types_extra_cov6_tests)

add_executable(curlee_types_extra_cov7_tests
  tests/types_extra_cov7_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_types_extra_cov7_tests PRIVATE include)
target_link_libraries(curlee_types_extra_cov7_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_types_extra_cov7_tests)

add_test(NAME curlee_types_extra_cov7_tests COMMAND curlee_types_extra_cov7_tests)

add_executable(curlee_types_extra_cov8_tests
  tests/types_extra_cov8_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_types_extra_cov8_tests PRIVATE include)
target_link_libraries(curlee_types_extra_cov8_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_types_extra_cov8_tests)

add_test(NAME curlee_types_extra_cov8_tests COMMAND curlee_types_extra_cov8_tests)

add_executable(curlee_types_extra_cov9_tests
  tests/types_extra_cov9_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_types_extra_cov9_tests PRIVATE include)
target_link_libraries(curlee_types_extra_cov9_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_types_extra_cov9_tests)

add_test(NAME curlee_types_extra_cov9_tests COMMAND curlee_types_extra_cov9_tests)

add_executable(curlee_types_extra_cov10_tests
  tests/types_extra_cov10_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_types_extra_cov10_tests PRIVATE include)
target_link_libraries(curlee_types_extra_cov10_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_types_extra_cov10_tests)

add_test(NAME curlee_types_extra_cov10_tests COMMAND curlee_types_extra_cov10_tests)
add_executable(curlee_types_extra_cov11_tests
  tests/types_extra_cov11_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_types_extra_cov11_tests PRIVATE include)
target_link_libraries(curlee_types_extra_cov11_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_types_extra_cov11_tests)

add_test(NAME curlee_types_extra_cov11_tests COMMAND curlee_types_extra_cov11_tests)
add_executable(curlee_coverage_r7_branch_3_tests
  tests/coverage_r7_branch_3_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_coverage_r7_branch_3_tests PRIVATE include)
target_link_libraries(curlee_coverage_r7_branch_3_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_coverage_r7_branch_3_tests)
add_test(NAME curlee_coverage_r7_branch_3_tests COMMAND curlee_coverage_r7_branch_3_tests)

add_executable(curlee_coverage_r8_typecheck_tests
  tests/coverage_r8_typecheck_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_coverage_r8_typecheck_tests PRIVATE include)
target_link_libraries(curlee_coverage_r8_typecheck_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_coverage_r8_typecheck_tests)
add_test(NAME curlee_coverage_r8_typecheck_tests COMMAND curlee_coverage_r8_typecheck_tests)

add_executable(curlee_coverage_r7_branch_1_tests
  tests/coverage_r7_branch_1_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_coverage_r7_branch_1_tests PRIVATE include)
target_link_libraries(curlee_coverage_r7_branch_1_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_coverage_r7_branch_1_tests)
add_test(NAME curlee_coverage_r7_branch_1_tests COMMAND curlee_coverage_r7_branch_1_tests)

add_executable(curlee_types_extra_cov12_tests
  tests/types_extra_cov12_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_types_extra_cov12_tests PRIVATE include)
target_link_libraries(curlee_types_extra_cov12_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_types_extra_cov12_tests)

add_test(NAME curlee_types_extra_cov12_tests COMMAND curlee_types_extra_cov12_tests)

add_executable(curlee_types_extra_cov13_tests
  tests/types_extra_cov13_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_types_extra_cov13_tests PRIVATE include)
target_link_libraries(curlee_types_extra_cov13_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_types_extra_cov13_tests)

add_test(NAME curlee_types_extra_cov13_tests COMMAND curlee_types_extra_cov13_tests)

add_executable(curlee_types_extra_cov14_tests
  tests/types_extra_cov14_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_types_extra_cov14_tests PRIVATE include)
target_link_libraries(curlee_types_extra_cov14_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_types_extra_cov14_tests)

add_test(NAME curlee_types_extra_cov14_tests COMMAND curlee_types_extra_cov14_tests)

add_executable(curlee_verification_checker_cov2_tests
  tests/verification_checker_cov2_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_checker_cov2_tests PRIVATE include)
curlee_add_build_info(curlee_verification_checker_cov2_tests)
target_link_libraries(curlee_verification_checker_cov2_tests PRIVATE Z3::Z3)

add_test(NAME curlee_verification_checker_cov2_tests COMMAND curlee_verification_checker_cov2_tests)

add_executable(curlee_verification_checker_cov3_tests
  tests/verification_checker_cov3_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_checker_cov3_tests PRIVATE include)
curlee_add_build_info(curlee_verification_checker_cov3_tests)
target_link_libraries(curlee_verification_checker_cov3_tests PRIVATE Z3::Z3)

add_test(NAME curlee_verification_checker_cov3_tests COMMAND curlee_verification_checker_cov3_tests)

add_executable(curlee_verification_checker_cov4_tests
  tests/verification_checker_cov4_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_checker_cov4_tests PRIVATE include)
curlee_add_build_info(curlee_verification_checker_cov4_tests)
target_link_libraries(curlee_verification_checker_cov4_tests PRIVATE Z3::Z3)

add_test(NAME curlee_verification_checker_cov4_tests COMMAND curlee_verification_checker_cov4_tests)

add_executable(curlee_verification_checker_cov5_tests
  tests/verification_checker_cov5_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_checker_cov5_tests PRIVATE include)
curlee_add_build_info(curlee_verification_checker_cov5_tests)
target_link_libraries(curlee_verification_checker_cov5_tests PRIVATE Z3::Z3)

add_test(NAME curlee_verification_checker_cov5_tests COMMAND curlee_verification_checker_cov5_tests)
add_executable(curlee_verification_checker_cov6_tests
  tests/verification_checker_cov6_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_checker_cov6_tests PRIVATE include)
curlee_add_build_info(curlee_verification_checker_cov6_tests)
target_link_libraries(curlee_verification_checker_cov6_tests PRIVATE Z3::Z3)

add_test(NAME curlee_verification_checker_cov6_tests COMMAND curlee_verification_checker_cov6_tests)

add_executable(curlee_verification_checker_cov7_tests
  tests/verification_checker_cov7_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_checker_cov7_tests PRIVATE include)
curlee_add_build_info(curlee_verification_checker_cov7_tests)
target_link_libraries(curlee_verification_checker_cov7_tests PRIVATE Z3::Z3)

add_test(NAME curlee_verification_checker_cov7_tests COMMAND curlee_verification_checker_cov7_tests)

add_executable(curlee_verification_checker_cov8_tests
  tests/verification_checker_cov8_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_checker_cov8_tests PRIVATE include)
curlee_add_build_info(curlee_verification_checker_cov8_tests)
target_link_libraries(curlee_verification_checker_cov8_tests PRIVATE Z3::Z3)

add_test(NAME curlee_verification_checker_cov8_tests COMMAND curlee_verification_checker_cov8_tests)

add_executable(curlee_verification_checker_cov9_tests
  tests/verification_checker_cov9_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_checker_cov9_tests PRIVATE include)
curlee_add_build_info(curlee_verification_checker_cov9_tests)
target_link_libraries(curlee_verification_checker_cov9_tests PRIVATE Z3::Z3)

add_test(NAME curlee_verification_checker_cov9_tests COMMAND curlee_verification_checker_cov9_tests)

add_executable(curlee_verification_checker_cov10_tests
  tests/verification_checker_cov10_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_checker_cov10_tests PRIVATE include)
curlee_add_build_info(curlee_verification_checker_cov10_tests)
target_link_libraries(curlee_verification_checker_cov10_tests PRIVATE Z3::Z3)

add_test(NAME curlee_verification_checker_cov10_tests COMMAND curlee_verification_checker_cov10_tests)

add_executable(curlee_verification_checker_cov11_tests
  tests/verification_checker_cov11_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_checker_cov11_tests PRIVATE include)
curlee_add_build_info(curlee_verification_checker_cov11_tests)
target_link_libraries(curlee_verification_checker_cov11_tests PRIVATE Z3::Z3)

add_test(NAME curlee_verification_checker_cov11_tests COMMAND curlee_verification_checker_cov11_tests)

add_executable(curlee_coverage_r7_branch_0_tests
  tests/coverage_r7_branch_0_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_coverage_r7_branch_0_tests PRIVATE include)
curlee_add_build_info(curlee_coverage_r7_branch_0_tests)
target_link_libraries(curlee_coverage_r7_branch_0_tests PRIVATE Z3::Z3)

add_test(NAME curlee_coverage_r7_branch_0_tests COMMAND curlee_coverage_r7_branch_0_tests)

add_executable(curlee_coverage_r8_checker_tests
  tests/coverage_r8_checker_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_coverage_r8_checker_tests PRIVATE include)
curlee_add_build_info(curlee_coverage_r8_checker_tests)
target_link_libraries(curlee_coverage_r8_checker_tests PRIVATE Z3::Z3)

add_test(NAME curlee_coverage_r8_checker_tests COMMAND curlee_coverage_r8_checker_tests)

add_executable(curlee_coverage_r11_compiler_codegen_tests
  tests/coverage_r11_compiler_codegen_tests.cpp
  src/codegen/codegen.cpp
  src/compiler/emitter.cpp
  src/compiler/emitter_array.cpp
  src/compiler/emitter_call.cpp
  src/compiler/emitter_expr.cpp
  src/compiler/emitter_expr_freestanding.cpp
  src/compiler/emitter_function.cpp
  src/codegen/codegen_ast_scan_box.cpp
  src/codegen/codegen_ast_scan_portio.cpp
  src/codegen/codegen_emit_box.cpp
  src/codegen/codegen_emit_expr.cpp
  src/codegen/codegen_emit_expr_call.cpp
  src/codegen/codegen_emit_expr_mem.cpp
  src/codegen/codegen_emit_function.cpp
  src/codegen/codegen_emit_helpers.cpp
  src/codegen/codegen_emit_program.cpp
  src/codegen/codegen_emit_stmt.cpp
  src/codegen/codegen_emit_types.cpp
  src/codegen/codegen_hosted.cpp
  src/compiler/emitter_operators.cpp
  src/compiler/emitter_stmt.cpp
  src/lexer/lexer.cpp
  ${CURLEE_PARSER_SOURCES}
  src/resolver/resolver.cpp
  src/resolver/module_loader.cpp
  src/source/line_map.cpp
  src/source/source_file.cpp
  src/types/type_check.cpp
  src/verification/cost_model.cpp
  src/verification/ghost_unfold.cpp
  src/verification/total_expr_pred.cpp
  src/verification/predicate_lowering.cpp
  src/verification/static_effects.cpp
  src/verification/static_frames.cpp
  src/verification/static_phys_frames.cpp
  src/verification/static_touches.cpp
  src/verification/body_effects.cpp
  src/verification/contract_static_mentions.cpp
  src/verification/solver.cpp
  src/verification/trust_boundary.cpp
  src/vm/vm.cpp
  src/vm/chunk_codec.cpp
)
target_include_directories(curlee_coverage_r11_compiler_codegen_tests PRIVATE include)
curlee_add_build_info(curlee_coverage_r11_compiler_codegen_tests)
target_link_libraries(curlee_coverage_r11_compiler_codegen_tests PRIVATE Z3::Z3)
add_test(NAME curlee_coverage_r11_compiler_codegen_tests COMMAND curlee_coverage_r11_compiler_codegen_tests)

add_executable(curlee_coverage_r10_checker_tests
  tests/coverage_r10_checker_tests.cpp
)
target_include_directories(curlee_coverage_r10_checker_tests PRIVATE include)
target_link_libraries(curlee_coverage_r10_checker_tests
  PRIVATE curlee_compiler_objects Z3::Z3)
add_test(NAME curlee_coverage_r10_checker_tests
  COMMAND curlee_coverage_r10_checker_tests)

add_executable(curlee_coverage_r11_checker_tests
  tests/coverage_r11_checker_tests.cpp
  src/lexer/lexer.cpp
  ${CURLEE_PARSER_SOURCES}
  src/types/type_check.cpp
  src/verification/cost_model.cpp
  src/verification/ghost_unfold.cpp
  src/verification/total_expr_pred.cpp
  src/verification/predicate_lowering.cpp
  src/verification/static_effects.cpp
  src/verification/static_frames.cpp
  src/verification/static_phys_frames.cpp
  src/verification/static_touches.cpp
  src/verification/body_effects.cpp
  src/verification/contract_static_mentions.cpp
  src/verification/solver.cpp
  src/verification/trust_boundary.cpp
)
target_include_directories(curlee_coverage_r11_checker_tests PRIVATE include)
curlee_add_build_info(curlee_coverage_r11_checker_tests)
target_link_libraries(curlee_coverage_r11_checker_tests PRIVATE Z3::Z3)
add_test(NAME curlee_coverage_r11_checker_tests
  COMMAND curlee_coverage_r11_checker_tests)

add_executable(curlee_coverage_r12_checker_tests
  tests/coverage_r12_checker_tests.cpp
  src/lexer/lexer.cpp
  ${CURLEE_PARSER_SOURCES}
  src/types/type_check.cpp
  src/verification/cost_model.cpp
  src/verification/ghost_unfold.cpp
  src/verification/total_expr_pred.cpp
  src/verification/predicate_lowering.cpp
  src/verification/static_effects.cpp
  src/verification/static_frames.cpp
  src/verification/static_phys_frames.cpp
  src/verification/static_touches.cpp
  src/verification/body_effects.cpp
  src/verification/contract_static_mentions.cpp
  src/verification/solver.cpp
  src/verification/trust_boundary.cpp
)
target_include_directories(curlee_coverage_r12_checker_tests PRIVATE include)
curlee_add_build_info(curlee_coverage_r12_checker_tests)
target_link_libraries(curlee_coverage_r12_checker_tests PRIVATE Z3::Z3)
add_test(NAME curlee_coverage_r12_checker_tests
  COMMAND curlee_coverage_r12_checker_tests)

add_executable(curlee_checker_cluster_cov_tests
  tests/checker_cluster_cov_tests.cpp
  src/lexer/lexer.cpp
  ${CURLEE_PARSER_SOURCES}
  src/types/type_check.cpp
  src/verification/cost_model.cpp
  src/verification/ghost_unfold.cpp
  src/verification/total_expr_pred.cpp
  src/verification/predicate_lowering.cpp
  src/verification/static_effects.cpp
  src/verification/static_frames.cpp
  src/verification/static_phys_frames.cpp
  src/verification/static_touches.cpp
  src/verification/body_effects.cpp
  src/verification/contract_static_mentions.cpp
  src/verification/solver.cpp
  src/verification/trust_boundary.cpp
)
target_include_directories(curlee_checker_cluster_cov_tests PRIVATE include)
curlee_add_build_info(curlee_checker_cluster_cov_tests)
target_link_libraries(curlee_checker_cluster_cov_tests PRIVATE Z3::Z3)
add_test(NAME curlee_checker_cluster_cov_tests
  COMMAND curlee_checker_cluster_cov_tests)

add_executable(curlee_checker_cov3b_tests
  tests/checker_cov3b_tests.cpp
  src/lexer/lexer.cpp
  ${CURLEE_PARSER_SOURCES}
  src/types/type_check.cpp
  src/verification/cost_model.cpp
  src/verification/ghost_unfold.cpp
  src/verification/total_expr_pred.cpp
  src/verification/predicate_lowering.cpp
  src/verification/static_effects.cpp
  src/verification/static_frames.cpp
  src/verification/static_phys_frames.cpp
  src/verification/static_touches.cpp
  src/verification/body_effects.cpp
  src/verification/contract_static_mentions.cpp
  src/verification/solver.cpp
  src/verification/trust_boundary.cpp
)
target_include_directories(curlee_checker_cov3b_tests PRIVATE include)
curlee_add_build_info(curlee_checker_cov3b_tests)
target_link_libraries(curlee_checker_cov3b_tests PRIVATE Z3::Z3)
add_test(NAME curlee_checker_cov3b_tests
  COMMAND curlee_checker_cov3b_tests)

add_executable(curlee_coverage_r12_bottom_tests
  tests/coverage_r12_bottom_tests.cpp
  src/lexer/lexer.cpp
  ${CURLEE_PARSER_SOURCES}
  src/types/type_check.cpp
  src/verification/cost_model.cpp
  src/verification/ghost_unfold.cpp
  src/verification/total_expr_pred.cpp
  src/verification/predicate_lowering.cpp
  src/verification/static_effects.cpp
  src/verification/static_frames.cpp
  src/verification/static_phys_frames.cpp
  src/verification/static_touches.cpp
  src/verification/body_effects.cpp
  src/verification/contract_static_mentions.cpp
  src/verification/solver.cpp
  src/verification/trust_boundary.cpp
)
target_compile_options(curlee_coverage_r12_bottom_tests PRIVATE -g1)
target_include_directories(curlee_coverage_r12_bottom_tests PRIVATE include)
curlee_add_build_info(curlee_coverage_r12_bottom_tests)
target_link_libraries(curlee_coverage_r12_bottom_tests PRIVATE Z3::Z3)
add_test(NAME curlee_coverage_r12_bottom_tests
  COMMAND curlee_coverage_r12_bottom_tests)

add_executable(curlee_coverage_r13_bottom_tests
  tests/coverage_r13_bottom_tests.cpp
  src/lexer/lexer.cpp
  ${CURLEE_PARSER_SOURCES}
  src/types/type_check.cpp
  src/verification/cost_model.cpp
  src/verification/ghost_unfold.cpp
  src/verification/total_expr_pred.cpp
  src/verification/predicate_lowering.cpp
  src/verification/static_effects.cpp
  src/verification/static_frames.cpp
  src/verification/static_phys_frames.cpp
  src/verification/static_touches.cpp
  src/verification/body_effects.cpp
  src/verification/contract_static_mentions.cpp
  src/verification/solver.cpp
  src/verification/trust_boundary.cpp
)
target_compile_options(curlee_coverage_r13_bottom_tests PRIVATE -g1)
target_include_directories(curlee_coverage_r13_bottom_tests PRIVATE include)
curlee_add_build_info(curlee_coverage_r13_bottom_tests)
target_link_libraries(curlee_coverage_r13_bottom_tests PRIVATE Z3::Z3)
add_test(NAME curlee_coverage_r13_bottom_tests
  COMMAND curlee_coverage_r13_bottom_tests)

add_executable(curlee_coverage_r13_top_tests
  tests/coverage_r13_top_tests.cpp
  src/lexer/lexer.cpp
  ${CURLEE_PARSER_SOURCES}
  src/types/type_check.cpp
  src/verification/cost_model.cpp
  src/verification/ghost_unfold.cpp
  src/verification/total_expr_pred.cpp
  src/verification/predicate_lowering.cpp
  src/verification/static_effects.cpp
  src/verification/static_frames.cpp
  src/verification/static_phys_frames.cpp
  src/verification/static_touches.cpp
  src/verification/body_effects.cpp
  src/verification/contract_static_mentions.cpp
  src/verification/solver.cpp
  src/verification/trust_boundary.cpp
)
target_compile_options(curlee_coverage_r13_top_tests PRIVATE -g1)
target_include_directories(curlee_coverage_r13_top_tests PRIVATE include)
curlee_add_build_info(curlee_coverage_r13_top_tests)
target_link_libraries(curlee_coverage_r13_top_tests PRIVATE Z3::Z3)
add_test(NAME curlee_coverage_r13_top_tests
  COMMAND curlee_coverage_r13_top_tests)

add_executable(curlee_coverage_r13_middle_tests
  tests/coverage_r13_middle_tests.cpp
  src/lexer/lexer.cpp
  ${CURLEE_PARSER_SOURCES}
  src/types/type_check.cpp
  src/verification/cost_model.cpp
  src/verification/ghost_unfold.cpp
  src/verification/total_expr_pred.cpp
  src/verification/predicate_lowering.cpp
  src/verification/static_effects.cpp
  src/verification/static_frames.cpp
  src/verification/static_phys_frames.cpp
  src/verification/static_touches.cpp
  src/verification/body_effects.cpp
  src/verification/contract_static_mentions.cpp
  src/verification/solver.cpp
  src/verification/trust_boundary.cpp
)
target_compile_options(curlee_coverage_r13_middle_tests PRIVATE -g1)
target_include_directories(curlee_coverage_r13_middle_tests PRIVATE include)
curlee_add_build_info(curlee_coverage_r13_middle_tests)
target_link_libraries(curlee_coverage_r13_middle_tests PRIVATE Z3::Z3)
add_test(NAME curlee_coverage_r13_middle_tests
  COMMAND curlee_coverage_r13_middle_tests)

add_executable(curlee_coverage_r14_top_tests
  tests/coverage_r14_top_tests.cpp
  src/lexer/lexer.cpp
  ${CURLEE_PARSER_SOURCES}
  src/types/type_check.cpp
  src/verification/cost_model.cpp
  src/verification/ghost_unfold.cpp
  src/verification/total_expr_pred.cpp
  src/verification/predicate_lowering.cpp
  src/verification/static_effects.cpp
  src/verification/static_frames.cpp
  src/verification/static_phys_frames.cpp
  src/verification/static_touches.cpp
  src/verification/body_effects.cpp
  src/verification/contract_static_mentions.cpp
  src/verification/solver.cpp
  src/verification/trust_boundary.cpp
)
target_compile_options(curlee_coverage_r14_top_tests PRIVATE -g1)
target_include_directories(curlee_coverage_r14_top_tests PRIVATE include)
curlee_add_build_info(curlee_coverage_r14_top_tests)
target_link_libraries(curlee_coverage_r14_top_tests PRIVATE Z3::Z3)
add_test(NAME curlee_coverage_r14_top_tests
  COMMAND curlee_coverage_r14_top_tests)

add_executable(curlee_coverage_r14b_b_tests
  tests/coverage_r14b_b_tests.cpp
  src/lexer/lexer.cpp
  ${CURLEE_PARSER_SOURCES}
  src/types/type_check.cpp
  src/verification/cost_model.cpp
  src/verification/ghost_unfold.cpp
  src/verification/total_expr_pred.cpp
  src/verification/predicate_lowering.cpp
  src/verification/static_effects.cpp
  src/verification/static_frames.cpp
  src/verification/static_phys_frames.cpp
  src/verification/static_touches.cpp
  src/verification/body_effects.cpp
  src/verification/contract_static_mentions.cpp
  src/verification/solver.cpp
  src/verification/trust_boundary.cpp
)
target_compile_options(curlee_coverage_r14b_b_tests PRIVATE -g1)
target_include_directories(curlee_coverage_r14b_b_tests PRIVATE include)
curlee_add_build_info(curlee_coverage_r14b_b_tests)
target_link_libraries(curlee_coverage_r14b_b_tests PRIVATE Z3::Z3)
add_test(NAME curlee_coverage_r14b_b_tests
  COMMAND curlee_coverage_r14b_b_tests)

add_executable(curlee_coverage_cov5c_smallfile_tests
  tests/coverage_cov5c_smallfile_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_coverage_cov5c_smallfile_tests PRIVATE include)
target_link_libraries(curlee_coverage_cov5c_smallfile_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_coverage_cov5c_smallfile_tests)
add_test(NAME curlee_coverage_cov5c_smallfile_tests
  COMMAND curlee_coverage_cov5c_smallfile_tests)
set_tests_properties(curlee_coverage_cov5c_smallfile_tests
  PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

add_executable(curlee_coverage_r15_tests
  tests/coverage_r15_tests.cpp
  src/lexer/lexer.cpp
  ${CURLEE_PARSER_SOURCES}
  src/types/type_check.cpp
  src/verification/cost_model.cpp
  src/verification/ghost_unfold.cpp
  src/verification/total_expr_pred.cpp
  src/verification/predicate_lowering.cpp
  src/verification/static_effects.cpp
  src/verification/static_frames.cpp
  src/verification/static_phys_frames.cpp
  src/verification/static_touches.cpp
  src/verification/body_effects.cpp
  src/verification/contract_static_mentions.cpp
  src/verification/solver.cpp
  src/verification/trust_boundary.cpp
)
target_compile_options(curlee_coverage_r15_tests PRIVATE -g1)
target_include_directories(curlee_coverage_r15_tests PRIVATE include)
curlee_add_build_info(curlee_coverage_r15_tests)
target_link_libraries(curlee_coverage_r15_tests PRIVATE Z3::Z3)
add_test(NAME curlee_coverage_r15_tests
  COMMAND curlee_coverage_r15_tests)

add_executable(curlee_coverage_r6_branches_b_tests
  tests/coverage_r6_branches_b_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_coverage_r6_branches_b_tests PRIVATE include)
curlee_add_build_info(curlee_coverage_r6_branches_b_tests)
target_link_libraries(curlee_coverage_r6_branches_b_tests PRIVATE Z3::Z3)
add_test(NAME curlee_coverage_r6_branches_b_tests
  COMMAND curlee_coverage_r6_branches_b_tests)

add_executable(curlee_verification_checker_internal_cov2_tests
  tests/verification_checker_internal_cov2_tests.cpp
  src/lexer/lexer.cpp
  ${CURLEE_PARSER_SOURCES}
  src/types/type_check.cpp
  src/verification/cost_model.cpp
  src/verification/ghost_unfold.cpp
  src/verification/total_expr_pred.cpp
  src/verification/predicate_lowering.cpp
  src/verification/static_effects.cpp
  src/verification/static_frames.cpp
  src/verification/static_phys_frames.cpp
  src/verification/static_touches.cpp
  src/verification/body_effects.cpp
  src/verification/contract_static_mentions.cpp
  src/verification/solver.cpp
  src/verification/trust_boundary.cpp
)
target_include_directories(curlee_verification_checker_internal_cov2_tests PRIVATE include)
target_link_libraries(curlee_verification_checker_internal_cov2_tests PRIVATE Z3::Z3)

add_test(NAME curlee_verification_checker_internal_cov2_tests COMMAND curlee_verification_checker_internal_cov2_tests)

add_executable(curlee_verification_checker_internal_cov3_tests
  tests/verification_checker_internal_cov3_tests.cpp
  src/lexer/lexer.cpp
  ${CURLEE_PARSER_SOURCES}
  src/types/type_check.cpp
  src/verification/cost_model.cpp
  src/verification/ghost_unfold.cpp
  src/verification/total_expr_pred.cpp
  src/verification/predicate_lowering.cpp
  src/verification/static_effects.cpp
  src/verification/static_frames.cpp
  src/verification/static_phys_frames.cpp
  src/verification/static_touches.cpp
  src/verification/body_effects.cpp
  src/verification/contract_static_mentions.cpp
  src/verification/solver.cpp
  src/verification/trust_boundary.cpp
)
target_include_directories(curlee_verification_checker_internal_cov3_tests PRIVATE include)
target_link_libraries(curlee_verification_checker_internal_cov3_tests PRIVATE Z3::Z3)

add_test(NAME curlee_verification_checker_internal_cov3_tests COMMAND curlee_verification_checker_internal_cov3_tests)

add_executable(curlee_verification_checker_internal_cov4_tests
  tests/verification_checker_internal_cov4_tests.cpp
  src/lexer/lexer.cpp
  ${CURLEE_PARSER_SOURCES}
  src/types/type_check.cpp
  src/verification/cost_model.cpp
  src/verification/ghost_unfold.cpp
  src/verification/total_expr_pred.cpp
  src/verification/predicate_lowering.cpp
  src/verification/static_effects.cpp
  src/verification/static_frames.cpp
  src/verification/static_phys_frames.cpp
  src/verification/static_touches.cpp
  src/verification/body_effects.cpp
  src/verification/contract_static_mentions.cpp
  src/verification/solver.cpp
  src/verification/trust_boundary.cpp
)
target_include_directories(curlee_verification_checker_internal_cov4_tests PRIVATE include)
target_link_libraries(curlee_verification_checker_internal_cov4_tests PRIVATE Z3::Z3)

add_test(NAME curlee_verification_checker_internal_cov4_tests COMMAND curlee_verification_checker_internal_cov4_tests)

add_executable(curlee_verification_checker_internal_cov5_tests
  tests/verification_checker_internal_cov5_tests.cpp
  src/lexer/lexer.cpp
  ${CURLEE_PARSER_SOURCES}
  src/types/type_check.cpp
  src/verification/cost_model.cpp
  src/verification/ghost_unfold.cpp
  src/verification/total_expr_pred.cpp
  src/verification/predicate_lowering.cpp
  src/verification/static_effects.cpp
  src/verification/static_frames.cpp
  src/verification/static_phys_frames.cpp
  src/verification/static_touches.cpp
  src/verification/body_effects.cpp
  src/verification/contract_static_mentions.cpp
  src/verification/solver.cpp
  src/verification/trust_boundary.cpp
)
target_include_directories(curlee_verification_checker_internal_cov5_tests PRIVATE include)
target_link_libraries(curlee_verification_checker_internal_cov5_tests PRIVATE Z3::Z3)

add_test(NAME curlee_verification_checker_internal_cov5_tests COMMAND curlee_verification_checker_internal_cov5_tests)

add_executable(curlee_verification_checker_internal_cov6_tests
  tests/verification_checker_internal_cov6_tests.cpp
  src/lexer/lexer.cpp
  ${CURLEE_PARSER_SOURCES}
  src/types/type_check.cpp
  src/verification/cost_model.cpp
  src/verification/ghost_unfold.cpp
  src/verification/total_expr_pred.cpp
  src/verification/predicate_lowering.cpp
  src/verification/static_effects.cpp
  src/verification/static_frames.cpp
  src/verification/static_phys_frames.cpp
  src/verification/static_touches.cpp
  src/verification/body_effects.cpp
  src/verification/contract_static_mentions.cpp
  src/verification/solver.cpp
  src/verification/trust_boundary.cpp
)
target_include_directories(curlee_verification_checker_internal_cov6_tests PRIVATE include)
target_link_libraries(curlee_verification_checker_internal_cov6_tests PRIVATE Z3::Z3)

add_test(NAME curlee_verification_checker_internal_cov6_tests COMMAND curlee_verification_checker_internal_cov6_tests)

add_executable(curlee_verification_checker_internal_cov7_tests
  tests/verification_checker_internal_cov7_tests.cpp
  src/lexer/lexer.cpp
  ${CURLEE_PARSER_SOURCES}
  src/types/type_check.cpp
  src/verification/cost_model.cpp
  src/verification/ghost_unfold.cpp
  src/verification/total_expr_pred.cpp
  src/verification/predicate_lowering.cpp
  src/verification/static_effects.cpp
  src/verification/static_frames.cpp
  src/verification/static_phys_frames.cpp
  src/verification/static_touches.cpp
  src/verification/body_effects.cpp
  src/verification/contract_static_mentions.cpp
  src/verification/solver.cpp
  src/verification/trust_boundary.cpp
)
target_include_directories(curlee_verification_checker_internal_cov7_tests PRIVATE include)
target_link_libraries(curlee_verification_checker_internal_cov7_tests PRIVATE Z3::Z3)

add_test(NAME curlee_verification_checker_internal_cov7_tests COMMAND curlee_verification_checker_internal_cov7_tests)

add_executable(curlee_verification_checker_internal_cov8_tests
  tests/verification_checker_internal_cov8_tests.cpp
  src/lexer/lexer.cpp
  ${CURLEE_PARSER_SOURCES}
  src/types/type_check.cpp
  src/verification/cost_model.cpp
  src/verification/ghost_unfold.cpp
  src/verification/total_expr_pred.cpp
  src/verification/predicate_lowering.cpp
  src/verification/static_effects.cpp
  src/verification/static_frames.cpp
  src/verification/static_phys_frames.cpp
  src/verification/static_touches.cpp
  src/verification/body_effects.cpp
  src/verification/contract_static_mentions.cpp
  src/verification/solver.cpp
  src/verification/trust_boundary.cpp
)
target_include_directories(curlee_verification_checker_internal_cov8_tests PRIVATE include)
target_link_libraries(curlee_verification_checker_internal_cov8_tests PRIVATE Z3::Z3)

add_test(NAME curlee_verification_checker_internal_cov8_tests COMMAND curlee_verification_checker_internal_cov8_tests)

add_executable(curlee_verification_checker_internal_cov9_tests
  tests/verification_checker_internal_cov9_tests.cpp
  src/lexer/lexer.cpp
  ${CURLEE_PARSER_SOURCES}
  src/types/type_check.cpp
  src/verification/cost_model.cpp
  src/verification/ghost_unfold.cpp
  src/verification/total_expr_pred.cpp
  src/verification/predicate_lowering.cpp
  src/verification/static_effects.cpp
  src/verification/static_frames.cpp
  src/verification/static_phys_frames.cpp
  src/verification/static_touches.cpp
  src/verification/body_effects.cpp
  src/verification/contract_static_mentions.cpp
  src/verification/solver.cpp
  src/verification/trust_boundary.cpp
)
target_include_directories(curlee_verification_checker_internal_cov9_tests PRIVATE include)
target_link_libraries(curlee_verification_checker_internal_cov9_tests PRIVATE Z3::Z3)

add_test(NAME curlee_verification_checker_internal_cov9_tests COMMAND curlee_verification_checker_internal_cov9_tests)

add_executable(curlee_verification_checker_internal_cov10_tests
  tests/verification_checker_internal_cov10_tests.cpp
  src/lexer/lexer.cpp
  ${CURLEE_PARSER_SOURCES}
  src/types/type_check.cpp
  src/verification/cost_model.cpp
  src/verification/ghost_unfold.cpp
  src/verification/total_expr_pred.cpp
  src/verification/predicate_lowering.cpp
  src/verification/static_effects.cpp
  src/verification/static_frames.cpp
  src/verification/static_phys_frames.cpp
  src/verification/static_touches.cpp
  src/verification/body_effects.cpp
  src/verification/contract_static_mentions.cpp
  src/verification/solver.cpp
  src/verification/trust_boundary.cpp
)
target_include_directories(curlee_verification_checker_internal_cov10_tests PRIVATE include)
target_link_libraries(curlee_verification_checker_internal_cov10_tests PRIVATE Z3::Z3)

add_test(NAME curlee_verification_checker_internal_cov10_tests COMMAND curlee_verification_checker_internal_cov10_tests)

add_executable(curlee_verification_checker_internal_cov11_tests
  tests/verification_checker_internal_cov11_tests.cpp
  src/lexer/lexer.cpp
  ${CURLEE_PARSER_SOURCES}
  src/types/type_check.cpp
  src/verification/cost_model.cpp
  src/verification/ghost_unfold.cpp
  src/verification/total_expr_pred.cpp
  src/verification/predicate_lowering.cpp
  src/verification/static_effects.cpp
  src/verification/static_frames.cpp
  src/verification/static_phys_frames.cpp
  src/verification/static_touches.cpp
  src/verification/body_effects.cpp
  src/verification/contract_static_mentions.cpp
  src/verification/solver.cpp
  src/verification/trust_boundary.cpp
)
target_include_directories(curlee_verification_checker_internal_cov11_tests PRIVATE include)
target_link_libraries(curlee_verification_checker_internal_cov11_tests PRIVATE Z3::Z3)

add_test(NAME curlee_verification_checker_internal_cov11_tests COMMAND curlee_verification_checker_internal_cov11_tests)

add_executable(curlee_verification_checker_internal_cov12_tests
  tests/verification_checker_internal_cov12_tests.cpp
  src/lexer/lexer.cpp
  ${CURLEE_PARSER_SOURCES}
  src/types/type_check.cpp
  src/verification/cost_model.cpp
  src/verification/ghost_unfold.cpp
  src/verification/total_expr_pred.cpp
  src/verification/predicate_lowering.cpp
  src/verification/static_effects.cpp
  src/verification/static_frames.cpp
  src/verification/static_phys_frames.cpp
  src/verification/static_touches.cpp
  src/verification/body_effects.cpp
  src/verification/contract_static_mentions.cpp
  src/verification/solver.cpp
  src/verification/trust_boundary.cpp
)
target_include_directories(curlee_verification_checker_internal_cov12_tests PRIVATE include)
target_link_libraries(curlee_verification_checker_internal_cov12_tests PRIVATE Z3::Z3)

add_test(NAME curlee_verification_checker_internal_cov12_tests COMMAND curlee_verification_checker_internal_cov12_tests)

add_executable(curlee_verification_checker_internal_cov13_tests
  tests/verification_checker_internal_cov13_tests.cpp
  src/lexer/lexer.cpp
  ${CURLEE_PARSER_SOURCES}
  src/types/type_check.cpp
  src/verification/cost_model.cpp
  src/verification/ghost_unfold.cpp
  src/verification/total_expr_pred.cpp
  src/verification/predicate_lowering.cpp
  src/verification/static_effects.cpp
  src/verification/static_frames.cpp
  src/verification/static_phys_frames.cpp
  src/verification/static_touches.cpp
  src/verification/body_effects.cpp
  src/verification/contract_static_mentions.cpp
  src/verification/solver.cpp
  src/verification/trust_boundary.cpp
)
target_include_directories(curlee_verification_checker_internal_cov13_tests PRIVATE include)
target_link_libraries(curlee_verification_checker_internal_cov13_tests PRIVATE Z3::Z3)

add_test(NAME curlee_verification_checker_internal_cov13_tests COMMAND curlee_verification_checker_internal_cov13_tests)

add_executable(curlee_verification_checker_internal_covm1_tests
  tests/verification_checker_internal_covm1_tests.cpp
  src/lexer/lexer.cpp
  ${CURLEE_PARSER_SOURCES}
  src/types/type_check.cpp
  src/verification/cost_model.cpp
  src/verification/ghost_unfold.cpp
  src/verification/total_expr_pred.cpp
  src/verification/predicate_lowering.cpp
  src/verification/static_effects.cpp
  src/verification/static_frames.cpp
  src/verification/static_phys_frames.cpp
  src/verification/static_touches.cpp
  src/verification/body_effects.cpp
  src/verification/contract_static_mentions.cpp
  src/verification/solver.cpp
  src/verification/trust_boundary.cpp
)
target_include_directories(curlee_verification_checker_internal_covm1_tests PRIVATE include)
target_link_libraries(curlee_verification_checker_internal_covm1_tests PRIVATE Z3::Z3)

add_test(NAME curlee_verification_checker_internal_covm1_tests COMMAND curlee_verification_checker_internal_covm1_tests)

add_executable(curlee_verification_cost_model_cov2_tests
  tests/verification_cost_model_cov2_tests.cpp
)
target_include_directories(curlee_verification_cost_model_cov2_tests PRIVATE include)
target_link_libraries(curlee_verification_cost_model_cov2_tests
  PRIVATE curlee_compiler_objects Z3::Z3
)
add_test(NAME curlee_verification_cost_model_cov2_tests
  COMMAND curlee_verification_cost_model_cov2_tests
)

add_executable(curlee_verification_cost_model_cov3_tests
  tests/verification_cost_model_cov3_tests.cpp
)
target_include_directories(curlee_verification_cost_model_cov3_tests PRIVATE include)
target_link_libraries(curlee_verification_cost_model_cov3_tests
  PRIVATE curlee_compiler_objects Z3::Z3
)
add_test(NAME curlee_verification_cost_model_cov3_tests
  COMMAND curlee_verification_cost_model_cov3_tests
)

add_executable(curlee_verification_cost_model_cov4_tests
  tests/verification_cost_model_cov4_tests.cpp
)
target_include_directories(curlee_verification_cost_model_cov4_tests PRIVATE include)
target_link_libraries(curlee_verification_cost_model_cov4_tests
  PRIVATE curlee_compiler_objects Z3::Z3
)
add_test(NAME curlee_verification_cost_model_cov4_tests
  COMMAND curlee_verification_cost_model_cov4_tests
)

add_executable(curlee_verification_cost_model_cov5_tests
  tests/verification_cost_model_cov5_tests.cpp
)
target_include_directories(curlee_verification_cost_model_cov5_tests PRIVATE include)
target_link_libraries(curlee_verification_cost_model_cov5_tests
  PRIVATE curlee_compiler_objects Z3::Z3
)
add_test(NAME curlee_verification_cost_model_cov5_tests
  COMMAND curlee_verification_cost_model_cov5_tests
)

add_executable(curlee_verification_cost_model_cov6_tests
  tests/verification_cost_model_cov6_tests.cpp
)
target_include_directories(curlee_verification_cost_model_cov6_tests PRIVATE include)
target_link_libraries(curlee_verification_cost_model_cov6_tests
  PRIVATE curlee_compiler_objects Z3::Z3
)
add_test(NAME curlee_verification_cost_model_cov6_tests
  COMMAND curlee_verification_cost_model_cov6_tests
)

add_executable(curlee_verification_cost_model_cov7_tests
  tests/verification_cost_model_cov7_tests.cpp
)
target_include_directories(curlee_verification_cost_model_cov7_tests PRIVATE include)
target_link_libraries(curlee_verification_cost_model_cov7_tests
  PRIVATE curlee_compiler_objects Z3::Z3
)
add_test(NAME curlee_verification_cost_model_cov7_tests
  COMMAND curlee_verification_cost_model_cov7_tests
)

add_executable(curlee_verification_cost_model_cov8_tests
  tests/verification_cost_model_cov8_tests.cpp
)
target_include_directories(curlee_verification_cost_model_cov8_tests PRIVATE include)
target_link_libraries(curlee_verification_cost_model_cov8_tests
  PRIVATE curlee_compiler_objects Z3::Z3
)
add_test(NAME curlee_verification_cost_model_cov8_tests
  COMMAND curlee_verification_cost_model_cov8_tests
)

add_executable(curlee_verification_cost_model_cov9_tests
  tests/verification_cost_model_cov9_tests.cpp
)
target_include_directories(curlee_verification_cost_model_cov9_tests PRIVATE include)
target_link_libraries(curlee_verification_cost_model_cov9_tests
  PRIVATE curlee_compiler_objects Z3::Z3
)
add_test(NAME curlee_verification_cost_model_cov9_tests
  COMMAND curlee_verification_cost_model_cov9_tests
)

add_executable(curlee_verification_cost_model_cov10_tests
  tests/verification_cost_model_cov10_tests.cpp
)
target_include_directories(curlee_verification_cost_model_cov10_tests PRIVATE include)
target_link_libraries(curlee_verification_cost_model_cov10_tests
  PRIVATE curlee_compiler_objects Z3::Z3
)
add_test(NAME curlee_verification_cost_model_cov10_tests
  COMMAND curlee_verification_cost_model_cov10_tests
)

add_executable(curlee_verification_predicate_lowering_cov2_tests
  tests/verification_predicate_lowering_cov2_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_predicate_lowering_cov2_tests PRIVATE include)
curlee_add_build_info(curlee_verification_predicate_lowering_cov2_tests)
target_link_libraries(curlee_verification_predicate_lowering_cov2_tests PRIVATE Z3::Z3)

add_test(
  NAME curlee_verification_predicate_lowering_cov2_tests
  COMMAND curlee_verification_predicate_lowering_cov2_tests
)

add_executable(curlee_verification_predicate_lowering_cov3_tests
  tests/verification_predicate_lowering_cov3_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_predicate_lowering_cov3_tests PRIVATE include)
curlee_add_build_info(curlee_verification_predicate_lowering_cov3_tests)
target_link_libraries(curlee_verification_predicate_lowering_cov3_tests PRIVATE Z3::Z3)

add_test(
  NAME curlee_verification_predicate_lowering_cov3_tests
  COMMAND curlee_verification_predicate_lowering_cov3_tests
)

add_executable(curlee_verification_predicate_lowering_cov4_tests
  tests/verification_predicate_lowering_cov4_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_predicate_lowering_cov4_tests PRIVATE include)
curlee_add_build_info(curlee_verification_predicate_lowering_cov4_tests)
target_link_libraries(curlee_verification_predicate_lowering_cov4_tests PRIVATE Z3::Z3)

add_test(
  NAME curlee_verification_predicate_lowering_cov4_tests
  COMMAND curlee_verification_predicate_lowering_cov4_tests
)

add_executable(curlee_verification_predicate_lowering_cov5_tests
  tests/verification_predicate_lowering_cov5_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_predicate_lowering_cov5_tests PRIVATE include)
curlee_add_build_info(curlee_verification_predicate_lowering_cov5_tests)
target_link_libraries(curlee_verification_predicate_lowering_cov5_tests PRIVATE Z3::Z3)

add_test(
  NAME curlee_verification_predicate_lowering_cov5_tests
  COMMAND curlee_verification_predicate_lowering_cov5_tests
)

add_executable(curlee_verification_predicate_lowering_cov6_tests
  tests/verification_predicate_lowering_cov6_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_predicate_lowering_cov6_tests PRIVATE include)
curlee_add_build_info(curlee_verification_predicate_lowering_cov6_tests)
target_link_libraries(curlee_verification_predicate_lowering_cov6_tests PRIVATE Z3::Z3)

add_test(
  NAME curlee_verification_predicate_lowering_cov6_tests
  COMMAND curlee_verification_predicate_lowering_cov6_tests
)

add_executable(curlee_verification_predicate_lowering_cov7_tests
  tests/verification_predicate_lowering_cov7_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_predicate_lowering_cov7_tests PRIVATE include)
curlee_add_build_info(curlee_verification_predicate_lowering_cov7_tests)
target_link_libraries(curlee_verification_predicate_lowering_cov7_tests PRIVATE Z3::Z3)

add_test(
  NAME curlee_verification_predicate_lowering_cov7_tests
  COMMAND curlee_verification_predicate_lowering_cov7_tests
)

add_executable(curlee_verification_predicate_lowering_cov8_tests
  tests/verification_predicate_lowering_cov8_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_predicate_lowering_cov8_tests PRIVATE include)
curlee_add_build_info(curlee_verification_predicate_lowering_cov8_tests)
target_link_libraries(curlee_verification_predicate_lowering_cov8_tests PRIVATE Z3::Z3)

add_test(
  NAME curlee_verification_predicate_lowering_cov8_tests
  COMMAND curlee_verification_predicate_lowering_cov8_tests
)

add_executable(curlee_verification_predicate_lowering_cov9_tests
  tests/verification_predicate_lowering_cov9_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_predicate_lowering_cov9_tests PRIVATE include)
curlee_add_build_info(curlee_verification_predicate_lowering_cov9_tests)
target_link_libraries(curlee_verification_predicate_lowering_cov9_tests PRIVATE Z3::Z3)

add_test(
  NAME curlee_verification_predicate_lowering_cov9_tests
  COMMAND curlee_verification_predicate_lowering_cov9_tests
)

add_executable(curlee_verification_predicate_lowering_cov10_tests
  tests/verification_predicate_lowering_cov10_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_predicate_lowering_cov10_tests PRIVATE include)
curlee_add_build_info(curlee_verification_predicate_lowering_cov10_tests)
target_link_libraries(curlee_verification_predicate_lowering_cov10_tests PRIVATE Z3::Z3)

add_test(
  NAME curlee_verification_predicate_lowering_cov10_tests
  COMMAND curlee_verification_predicate_lowering_cov10_tests
)

add_executable(curlee_verification_predicate_lowering_cov11_tests
  tests/verification_predicate_lowering_cov11_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_predicate_lowering_cov11_tests PRIVATE include)
curlee_add_build_info(curlee_verification_predicate_lowering_cov11_tests)
target_link_libraries(curlee_verification_predicate_lowering_cov11_tests PRIVATE Z3::Z3)

add_test(
  NAME curlee_verification_predicate_lowering_cov11_tests
  COMMAND curlee_verification_predicate_lowering_cov11_tests
)

add_executable(curlee_verification_predicate_lowering_covm1_tests
  tests/verification_predicate_lowering_covm1_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_predicate_lowering_covm1_tests PRIVATE include)
curlee_add_build_info(curlee_verification_predicate_lowering_covm1_tests)
target_link_libraries(curlee_verification_predicate_lowering_covm1_tests PRIVATE Z3::Z3)

add_test(
  NAME curlee_verification_predicate_lowering_covm1_tests
  COMMAND curlee_verification_predicate_lowering_covm1_tests
)

add_executable(curlee_verification_predicate_lowering_covm2_tests
  tests/verification_predicate_lowering_covm2_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_predicate_lowering_covm2_tests PRIVATE include)
curlee_add_build_info(curlee_verification_predicate_lowering_covm2_tests)
target_link_libraries(curlee_verification_predicate_lowering_covm2_tests PRIVATE Z3::Z3)

add_test(
  NAME curlee_verification_predicate_lowering_covm2_tests
  COMMAND curlee_verification_predicate_lowering_covm2_tests
)

add_executable(curlee_verification_predicate_lowering_covm3_tests
  tests/verification_predicate_lowering_covm3_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_predicate_lowering_covm3_tests PRIVATE include)
curlee_add_build_info(curlee_verification_predicate_lowering_covm3_tests)
target_link_libraries(curlee_verification_predicate_lowering_covm3_tests PRIVATE Z3::Z3)

add_test(
  NAME curlee_verification_predicate_lowering_covm3_tests
  COMMAND curlee_verification_predicate_lowering_covm3_tests
)

add_executable(curlee_verification_predicate_lowering_covm4_tests
  tests/verification_predicate_lowering_covm4_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_predicate_lowering_covm4_tests PRIVATE include)
curlee_add_build_info(curlee_verification_predicate_lowering_covm4_tests)
target_link_libraries(curlee_verification_predicate_lowering_covm4_tests PRIVATE Z3::Z3)

add_test(
  NAME curlee_verification_predicate_lowering_covm4_tests
  COMMAND curlee_verification_predicate_lowering_covm4_tests
)

add_executable(curlee_verification_predicate_lowering_covm5_tests
  tests/verification_predicate_lowering_covm5_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_predicate_lowering_covm5_tests PRIVATE include)
curlee_add_build_info(curlee_verification_predicate_lowering_covm5_tests)
target_link_libraries(curlee_verification_predicate_lowering_covm5_tests PRIVATE Z3::Z3)

add_test(
  NAME curlee_verification_predicate_lowering_covm5_tests
  COMMAND curlee_verification_predicate_lowering_covm5_tests
)

add_executable(curlee_verification_predicate_lowering_covm6_tests
  tests/verification_predicate_lowering_covm6_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_predicate_lowering_covm6_tests PRIVATE include)
curlee_add_build_info(curlee_verification_predicate_lowering_covm6_tests)
target_link_libraries(curlee_verification_predicate_lowering_covm6_tests PRIVATE Z3::Z3)

add_test(
  NAME curlee_verification_predicate_lowering_covm6_tests
  COMMAND curlee_verification_predicate_lowering_covm6_tests
)

add_executable(curlee_verification_predicate_lowering_covm7_tests
  tests/verification_predicate_lowering_covm7_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_predicate_lowering_covm7_tests PRIVATE include)
curlee_add_build_info(curlee_verification_predicate_lowering_covm7_tests)
target_link_libraries(curlee_verification_predicate_lowering_covm7_tests PRIVATE Z3::Z3)

add_test(
  NAME curlee_verification_predicate_lowering_covm7_tests
  COMMAND curlee_verification_predicate_lowering_covm7_tests
)

add_executable(curlee_verification_predicate_lowering_covm8_tests
  tests/verification_predicate_lowering_covm8_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_predicate_lowering_covm8_tests PRIVATE include)
curlee_add_build_info(curlee_verification_predicate_lowering_covm8_tests)
target_link_libraries(curlee_verification_predicate_lowering_covm8_tests PRIVATE Z3::Z3)

add_test(
  NAME curlee_verification_predicate_lowering_covm8_tests
  COMMAND curlee_verification_predicate_lowering_covm8_tests
)

add_executable(curlee_verification_predicate_lowering_covm9_tests
  tests/verification_predicate_lowering_covm9_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_predicate_lowering_covm9_tests PRIVATE include)
curlee_add_build_info(curlee_verification_predicate_lowering_covm9_tests)
target_link_libraries(curlee_verification_predicate_lowering_covm9_tests PRIVATE Z3::Z3)

add_test(
  NAME curlee_verification_predicate_lowering_covm9_tests
  COMMAND curlee_verification_predicate_lowering_covm9_tests
)

add_executable(curlee_verification_predicate_lowering_covm10_tests
  tests/verification_predicate_lowering_covm10_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_predicate_lowering_covm10_tests PRIVATE include)
curlee_add_build_info(curlee_verification_predicate_lowering_covm10_tests)
target_link_libraries(curlee_verification_predicate_lowering_covm10_tests PRIVATE Z3::Z3)

add_test(
  NAME curlee_verification_predicate_lowering_covm10_tests
  COMMAND curlee_verification_predicate_lowering_covm10_tests
)

add_executable(curlee_verification_predicate_lowering_covm11_tests
  tests/verification_predicate_lowering_covm11_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_verification_predicate_lowering_covm11_tests PRIVATE include)
curlee_add_build_info(curlee_verification_predicate_lowering_covm11_tests)
target_link_libraries(curlee_verification_predicate_lowering_covm11_tests PRIVATE Z3::Z3)

add_test(
  NAME curlee_verification_predicate_lowering_covm11_tests
  COMMAND curlee_verification_predicate_lowering_covm11_tests
)

add_executable(curlee_vm_cov2_tests
  tests/vm_cov2_tests.cpp
)
target_include_directories(curlee_vm_cov2_tests PRIVATE include)
target_link_libraries(curlee_vm_cov2_tests
  PRIVATE curlee_compiler_objects Z3::Z3
)
add_test(NAME curlee_vm_cov2_tests COMMAND curlee_vm_cov2_tests)
add_executable(curlee_vm_cov3_tests
  tests/vm_cov3_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_vm_cov3_tests PRIVATE include)
target_link_libraries(curlee_vm_cov3_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_vm_cov3_tests)

add_test(NAME curlee_vm_cov3_tests COMMAND curlee_vm_cov3_tests)

add_executable(curlee_vm_cov4_tests
  tests/vm_cov4_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_vm_cov4_tests PRIVATE include)
target_link_libraries(curlee_vm_cov4_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_vm_cov4_tests)

add_test(NAME curlee_vm_cov4_tests COMMAND curlee_vm_cov4_tests)

add_executable(curlee_vm_cov5_tests
  tests/vm_cov5_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_vm_cov5_tests PRIVATE include)
target_link_libraries(curlee_vm_cov5_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_vm_cov5_tests)

add_test(NAME curlee_vm_cov5_tests COMMAND curlee_vm_cov5_tests)

add_executable(curlee_vm_cov6_tests
  tests/vm_cov6_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_vm_cov6_tests PRIVATE include)
target_link_libraries(curlee_vm_cov6_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_vm_cov6_tests)

add_test(NAME curlee_vm_cov6_tests COMMAND curlee_vm_cov6_tests)
add_executable(curlee_coverage_r7_branch_2_tests
  tests/coverage_r7_branch_2_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_coverage_r7_branch_2_tests PRIVATE include)
target_link_libraries(curlee_coverage_r7_branch_2_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_coverage_r7_branch_2_tests)
add_test(NAME curlee_coverage_r7_branch_2_tests COMMAND curlee_coverage_r7_branch_2_tests)

add_executable(curlee_coverage_r8_vm_tests
  tests/coverage_r8_vm_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_coverage_r8_vm_tests PRIVATE include)
target_link_libraries(curlee_coverage_r8_vm_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_coverage_r8_vm_tests)
add_test(NAME curlee_coverage_r8_vm_tests COMMAND curlee_coverage_r8_vm_tests)
add_executable(curlee_coverage_r9_vm_types_tests
  tests/coverage_r9_vm_types_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_coverage_r9_vm_types_tests PRIVATE include)
target_link_libraries(curlee_coverage_r9_vm_types_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_coverage_r9_vm_types_tests)
add_test(NAME curlee_coverage_r9_vm_types_tests COMMAND curlee_coverage_r9_vm_types_tests)

add_executable(curlee_coverage_r10_vm_types_compiler_codegen_tests
  tests/coverage_r10_vm_types_compiler_codegen_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_coverage_r10_vm_types_compiler_codegen_tests PRIVATE include)
curlee_add_build_info(curlee_coverage_r10_vm_types_compiler_codegen_tests)
target_link_libraries(curlee_coverage_r10_vm_types_compiler_codegen_tests PRIVATE Z3::Z3)
add_test(NAME curlee_coverage_r10_vm_types_compiler_codegen_tests COMMAND curlee_coverage_r10_vm_types_compiler_codegen_tests)

add_executable(curlee_vm_float_cov2_tests
  tests/vm_float_cov2_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_vm_float_cov2_tests PRIVATE include)
target_link_libraries(curlee_vm_float_cov2_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_vm_float_cov2_tests)

add_test(NAME curlee_vm_float_cov2_tests COMMAND curlee_vm_float_cov2_tests)

add_executable(curlee_vm_control_flow_cov2_tests
  tests/vm_control_flow_cov2_tests.cpp
)
target_include_directories(curlee_vm_control_flow_cov2_tests PRIVATE include)
target_link_libraries(curlee_vm_control_flow_cov2_tests
  PRIVATE curlee_compiler_objects Z3::Z3
)
add_test(NAME curlee_vm_control_flow_cov2_tests COMMAND curlee_vm_control_flow_cov2_tests)

add_executable(curlee_bundle_cov2_tests
  tests/bundle_cov2_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_bundle_cov2_tests PRIVATE include)
target_link_libraries(curlee_bundle_cov2_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_bundle_cov2_tests)

add_test(NAME curlee_bundle_cov2_tests COMMAND curlee_bundle_cov2_tests)

add_executable(curlee_lexer_cov2_tests
  tests/lexer_cov2_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_lexer_cov2_tests PRIVATE include)
target_link_libraries(curlee_lexer_cov2_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_lexer_cov2_tests)

add_test(NAME curlee_lexer_cov2_tests COMMAND curlee_lexer_cov2_tests)

add_executable(curlee_module_loader_cov2_tests
  tests/module_loader_cov2_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_module_loader_cov2_tests PRIVATE include)
target_link_libraries(curlee_module_loader_cov2_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_module_loader_cov2_tests)

add_test(NAME curlee_module_loader_cov2_tests COMMAND curlee_module_loader_cov2_tests)

add_executable(curlee_lsp_internal_cov2_tests
  tests/lsp_internal_cov2_tests.cpp
  ${CURLEE_LSP_JSON_OBJECTS}
  ${CURLEE_LSP_FRONTEND_OBJECTS}
)
target_include_directories(curlee_lsp_internal_cov2_tests PRIVATE include)
target_link_libraries(curlee_lsp_internal_cov2_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_lsp_internal_cov2_tests)

add_test(NAME curlee_lsp_internal_cov2_tests COMMAND curlee_lsp_internal_cov2_tests)

add_executable(curlee_lsp_internal_cov3_tests
  tests/lsp_internal_cov3_tests.cpp
  ${CURLEE_LSP_JSON_OBJECTS}
  ${CURLEE_LSP_FRONTEND_OBJECTS}
)
target_include_directories(curlee_lsp_internal_cov3_tests PRIVATE include)
target_link_libraries(curlee_lsp_internal_cov3_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_lsp_internal_cov3_tests)

add_test(NAME curlee_lsp_internal_cov3_tests COMMAND curlee_lsp_internal_cov3_tests)

add_executable(curlee_lsp_features_internal_tests
  tests/lsp_features_internal_tests.cpp
  ${CURLEE_LSP_JSON_OBJECTS}
  ${CURLEE_LSP_FRONTEND_OBJECTS}
)
target_include_directories(curlee_lsp_features_internal_tests PRIVATE include)
target_link_libraries(curlee_lsp_features_internal_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_lsp_features_internal_tests)

add_test(NAME curlee_lsp_features_internal_tests COMMAND curlee_lsp_features_internal_tests)

add_executable(curlee_ingest_robustness_cov2_tests
  tests/ingest_robustness_cov2_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_ingest_robustness_cov2_tests PRIVATE include)
target_link_libraries(curlee_ingest_robustness_cov2_tests PRIVATE Z3::Z3 Threads::Threads)
curlee_add_build_info(curlee_ingest_robustness_cov2_tests)

add_test(NAME curlee_ingest_robustness_cov2_tests COMMAND curlee_ingest_robustness_cov2_tests)
set_tests_properties(curlee_ingest_robustness_cov2_tests
                     PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR} TIMEOUT 300)

# Fixture-relative extracted suites keep the source-tree working directory.
set_tests_properties(
  curlee_cli_bad_args_cov3_tests curlee_cli_bad_args_cov6_tests
  curlee_cli_profile_cov2_tests
  PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
)

add_executable(curlee_coverage_r8_other_tests
  tests/coverage_r8_other_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_coverage_r8_other_tests PRIVATE include)
target_link_libraries(curlee_coverage_r8_other_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_coverage_r8_other_tests)
add_test(NAME curlee_coverage_r8_other_tests COMMAND curlee_coverage_r8_other_tests)

add_executable(curlee_coverage_r9_tests
  tests/coverage_r9_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
  ${CURLEE_LSP_JSON_OBJECTS}
)
target_include_directories(curlee_coverage_r9_tests PRIVATE include)
target_link_libraries(curlee_coverage_r9_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_coverage_r9_tests)
add_test(NAME curlee_coverage_r9_tests COMMAND curlee_coverage_r9_tests)

add_executable(curlee_coverage_r9_verification_tests
  tests/coverage_r9_verification_tests.cpp
)
target_include_directories(curlee_coverage_r9_verification_tests PRIVATE include)
target_link_libraries(curlee_coverage_r9_verification_tests
  PRIVATE curlee_compiler_objects Z3::Z3)
add_test(NAME curlee_coverage_r9_verification_tests
  COMMAND curlee_coverage_r9_verification_tests)

add_executable(curlee_coverage_r9_parser_checker_tests
  tests/coverage_r9_parser_checker_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_coverage_r9_parser_checker_tests PRIVATE include)
curlee_add_build_info(curlee_coverage_r9_parser_checker_tests)
target_link_libraries(curlee_coverage_r9_parser_checker_tests PRIVATE Z3::Z3)
add_test(NAME curlee_coverage_r9_parser_checker_tests COMMAND curlee_coverage_r9_parser_checker_tests)

add_executable(curlee_coverage_r10_tests
  tests/coverage_r10_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_coverage_r10_tests PRIVATE include)
target_link_libraries(curlee_coverage_r10_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_coverage_r10_tests)
add_test(NAME curlee_coverage_r10_tests COMMAND curlee_coverage_r10_tests)
set_tests_properties(curlee_coverage_r10_tests
  PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

add_executable(curlee_coverage_r10_lsp_tests
  tests/coverage_r10_lsp_tests.cpp
  ${CURLEE_LSP_JSON_OBJECTS}
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_coverage_r10_lsp_tests PRIVATE include)
target_link_libraries(curlee_coverage_r10_lsp_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_coverage_r10_lsp_tests)
add_test(NAME curlee_coverage_r10_lsp_tests COMMAND curlee_coverage_r10_lsp_tests)

add_executable(curlee_coverage_r11_vm_types_tests
  tests/coverage_r11_vm_types_tests.cpp
  ${CURLEE_COMPILER_SOURCES}
)
target_include_directories(curlee_coverage_r11_vm_types_tests PRIVATE include)
target_link_libraries(curlee_coverage_r11_vm_types_tests PRIVATE Z3::Z3)
curlee_add_build_info(curlee_coverage_r11_vm_types_tests)
add_test(NAME curlee_coverage_r11_vm_types_tests COMMAND curlee_coverage_r11_vm_types_tests)

add_executable(curlee_coverage_r12_branches_tests
  tests/coverage_r12_branches_tests.cpp
)
target_include_directories(curlee_coverage_r12_branches_tests PRIVATE include)
target_link_libraries(curlee_coverage_r12_branches_tests
  PRIVATE curlee_compiler_objects Z3::Z3)
add_test(NAME curlee_coverage_r12_branches_tests
  COMMAND curlee_coverage_r12_branches_tests)

add_executable(curlee_coverage_gap_tests
  tests/coverage_gap_tests.cpp
)
target_include_directories(curlee_coverage_gap_tests PRIVATE include)
target_link_libraries(curlee_coverage_gap_tests
  PRIVATE curlee_compiler_objects Z3::Z3)
add_test(NAME curlee_coverage_gap_tests
  COMMAND curlee_coverage_gap_tests)

# Coverage round D (small files): focused gap tests for token.h,
# type.h, lexer.cpp, npy_reader.cpp, chunk_codec.cpp, bundle.cpp,
# module_loader.cpp, ingest.cpp, resolver.cpp, parser_dumper_stmt.cpp
# and vm.cpp. Header-only sweeps build standalone; the rest link the
# shared compiler objects like the other recent coverage targets.
add_executable(curlee_token_cov_tests
  tests/token_cov_tests.cpp
)
target_include_directories(curlee_token_cov_tests PRIVATE include)
curlee_add_build_info(curlee_token_cov_tests)
add_test(NAME curlee_token_cov_tests COMMAND curlee_token_cov_tests)

add_executable(curlee_types_extra_cov16_tests
  tests/types_extra_cov16_tests.cpp
)
target_include_directories(curlee_types_extra_cov16_tests PRIVATE include)
curlee_add_build_info(curlee_types_extra_cov16_tests)
add_test(NAME curlee_types_extra_cov16_tests COMMAND curlee_types_extra_cov16_tests)

add_executable(curlee_lexer_cov3_tests
  tests/lexer_cov3_tests.cpp
)
target_include_directories(curlee_lexer_cov3_tests PRIVATE include)
target_link_libraries(curlee_lexer_cov3_tests
  PRIVATE curlee_compiler_objects Z3::Z3)
curlee_add_build_info(curlee_lexer_cov3_tests)
add_test(NAME curlee_lexer_cov3_tests COMMAND curlee_lexer_cov3_tests)

add_executable(curlee_npy_reader_cov3_tests
  tests/npy_reader_cov3_tests.cpp
)
target_include_directories(curlee_npy_reader_cov3_tests PRIVATE include)
target_link_libraries(curlee_npy_reader_cov3_tests
  PRIVATE curlee_compiler_objects Z3::Z3)
curlee_add_build_info(curlee_npy_reader_cov3_tests)
add_test(NAME curlee_npy_reader_cov3_tests COMMAND curlee_npy_reader_cov3_tests)

add_executable(curlee_chunk_codec_cov2_tests
  tests/chunk_codec_cov2_tests.cpp
)
target_include_directories(curlee_chunk_codec_cov2_tests PRIVATE include)
target_link_libraries(curlee_chunk_codec_cov2_tests
  PRIVATE curlee_compiler_objects Z3::Z3)
curlee_add_build_info(curlee_chunk_codec_cov2_tests)
add_test(NAME curlee_chunk_codec_cov2_tests COMMAND curlee_chunk_codec_cov2_tests)

add_executable(curlee_bundle_cov3_tests
  tests/bundle_cov3_tests.cpp
)
target_include_directories(curlee_bundle_cov3_tests PRIVATE include)
target_link_libraries(curlee_bundle_cov3_tests
  PRIVATE curlee_compiler_objects Z3::Z3)
curlee_add_build_info(curlee_bundle_cov3_tests)
add_test(NAME curlee_bundle_cov3_tests COMMAND curlee_bundle_cov3_tests)

add_executable(curlee_module_loader_cov3_tests
  tests/module_loader_cov3_tests.cpp
)
target_include_directories(curlee_module_loader_cov3_tests PRIVATE include)
target_link_libraries(curlee_module_loader_cov3_tests
  PRIVATE curlee_compiler_objects Z3::Z3)
curlee_add_build_info(curlee_module_loader_cov3_tests)
add_test(NAME curlee_module_loader_cov3_tests COMMAND curlee_module_loader_cov3_tests)

add_executable(curlee_ingest_cov3_tests
  tests/ingest_cov3_tests.cpp
)
target_include_directories(curlee_ingest_cov3_tests PRIVATE include)
target_link_libraries(curlee_ingest_cov3_tests
  PRIVATE curlee_compiler_objects Z3::Z3)
curlee_add_build_info(curlee_ingest_cov3_tests)
add_test(NAME curlee_ingest_cov3_tests COMMAND curlee_ingest_cov3_tests)

add_executable(curlee_resolver_cov2_tests
  tests/resolver_cov2_tests.cpp
)
target_include_directories(curlee_resolver_cov2_tests PRIVATE include)
target_link_libraries(curlee_resolver_cov2_tests
  PRIVATE curlee_compiler_objects Z3::Z3)
curlee_add_build_info(curlee_resolver_cov2_tests)
add_test(NAME curlee_resolver_cov2_tests COMMAND curlee_resolver_cov2_tests)

add_executable(curlee_dumper_stmt_cov2_tests
  tests/dumper_stmt_cov2_tests.cpp
)
target_include_directories(curlee_dumper_stmt_cov2_tests PRIVATE include)
target_link_libraries(curlee_dumper_stmt_cov2_tests
  PRIVATE curlee_compiler_objects Z3::Z3)
curlee_add_build_info(curlee_dumper_stmt_cov2_tests)
add_test(NAME curlee_dumper_stmt_cov2_tests COMMAND curlee_dumper_stmt_cov2_tests)

add_executable(curlee_vm_cov7_tests
  tests/vm_cov7_tests.cpp
)
target_include_directories(curlee_vm_cov7_tests PRIVATE include)
target_link_libraries(curlee_vm_cov7_tests
  PRIVATE curlee_compiler_objects Z3::Z3)
curlee_add_build_info(curlee_vm_cov7_tests)
add_test(NAME curlee_vm_cov7_tests COMMAND curlee_vm_cov7_tests)

# Release tarballs (issue #388): one TGZ of the complete install layout,
# explicitly Linux-only in file name, system name and description.
set(CPACK_PACKAGE_NAME "curlee")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_VENDOR "Capsize LLC")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Curlee verification-first programming language (Linux-only)")
set(CPACK_SYSTEM_NAME "Linux")
set(CPACK_PACKAGE_FILE_NAME "curlee-${PROJECT_VERSION}-linux-${CMAKE_SYSTEM_PROCESSOR}")
set(CPACK_GENERATOR "TGZ")
set(CPACK_ARCHIVE_COMPONENT_INSTALL OFF)
include(CPack)
