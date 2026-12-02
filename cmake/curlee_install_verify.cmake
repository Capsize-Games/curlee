# Verifies a Curlee install prefix (issue #388). Fails loudly when any
# piece of the complete install layout is missing, so `cmake --install`
# and CPack never report success for an incomplete tree.
#
# At install time (via install(SCRIPT)) the prefix defaults to
# $ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}. Standalone:
#   cmake -DCURLEE_VERIFY_PREFIX=<dir> -P cmake/curlee_install_verify.cmake
if(NOT DEFINED CURLEE_VERIFY_PREFIX OR "${CURLEE_VERIFY_PREFIX}" STREQUAL "")
  if(DEFINED ENV{DESTDIR} AND NOT "$ENV{DESTDIR}" STREQUAL "")
    set(CURLEE_VERIFY_PREFIX "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}")
  else()
    set(CURLEE_VERIFY_PREFIX "${CMAKE_INSTALL_PREFIX}")
  endif()
endif()

if(NOT DEFINED CURLEE_VERIFY_BINDIR)
  set(CURLEE_VERIFY_BINDIR "bin")
endif()
if(NOT DEFINED CURLEE_VERIFY_DATADIR)
  set(CURLEE_VERIFY_DATADIR "share")
endif()
if(NOT DEFINED CURLEE_VERIFY_INCLUDEDIR)
  set(CURLEE_VERIFY_INCLUDEDIR "include")
endif()

set(_missing "")

macro(curlee_verify_required _rel)
  if(NOT EXISTS "${CURLEE_VERIFY_PREFIX}/${_rel}")
    list(APPEND _missing "${_rel}")
  endif()
endmacro()

# Installed binaries.
curlee_verify_required("${CURLEE_VERIFY_BINDIR}/curlee")
curlee_verify_required("${CURLEE_VERIFY_BINDIR}/curlee_lsp")

# Hosted and freestanding runtime sources and headers.
foreach(_rt IN ITEMS rt.c rt.h rt_hosted.c rt_hosted.h crt0.S
    crt0_i386.S linker.ld libgcc32_helpers.c)
  curlee_verify_required(
    "${CURLEE_VERIFY_DATADIR}/curlee/runtime/${_rt}")
endforeach()

# Versioned standard library modules.
foreach(_mod IN ITEMS fs io math rng tty vec)
  curlee_verify_required(
    "${CURLEE_VERIFY_DATADIR}/curlee/stdlib/v1/std/${_mod}.curlee")
endforeach()

# Public C++ headers (embedding API surface).
foreach(_hdr IN ITEMS cli/cli.h resolver/resolver.h vm/vm.h)
  curlee_verify_required(
    "${CURLEE_VERIFY_INCLUDEDIR}/curlee/${_hdr}")
endforeach()

if(_missing)
  list(JOIN _missing "\n  " _missing_text)
  message(FATAL_ERROR
    "curlee install at '${CURLEE_VERIFY_PREFIX}' is incomplete; "
    "missing:\n  ${_missing_text}")
endif()

message(STATUS
  "curlee install at '${CURLEE_VERIFY_PREFIX}' is complete")
