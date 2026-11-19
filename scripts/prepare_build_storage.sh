#!/usr/bin/env bash
# SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
# Keep workstation CI build products off the nearly full system volume.
set -euo pipefail
if [[ -z "${CURLEE_BUILD_STORAGE:-}" ]] && ! mountpoint -q /media/joe/Megatron; then
  echo "external build volume is not mounted" >&2
  exit 1
fi
storage="${CURLEE_BUILD_STORAGE:-/media/joe/Megatron/curlee-ci-builds}"
revision="${GITHUB_SHA:?GITHUB_SHA is required for isolated build storage}"
if [[ ! "$revision" =~ ^[0-9a-f]{40,64}$ ]]; then
  echo "invalid build revision" >&2
  exit 1
fi
run="${GITHUB_RUN_ID:?GITHUB_RUN_ID is required}"
attempt="${GITHUB_RUN_ATTEMPT:?GITHUB_RUN_ATTEMPT is required}"
job="${GITHUB_JOB:?GITHUB_JOB is required}"
variant="${CURLEE_BUILD_VARIANT:-default}"
runner_name="${RUNNER_NAME:?RUNNER_NAME is required}"
runner_os="${RUNNER_OS:?RUNNER_OS is required}"
runner_arch="${RUNNER_ARCH:?RUNNER_ARCH is required}"
if [[ ! "$run" =~ ^[0-9]+$ || ! "$attempt" =~ ^[0-9]+$ ||
      ! "$job" =~ ^[a-zA-Z0-9_-]+$ || ! "$variant" =~ ^[a-zA-Z0-9_-]+$ ]]; then
  echo "invalid build job identity" >&2
  exit 1
fi
if [[ ! "$runner_name" =~ ^[a-zA-Z0-9_-]+$ ||
      ! "$runner_os" =~ ^[a-zA-Z0-9_-]+$ ||
      ! "$runner_arch" =~ ^[a-zA-Z0-9_-]+$ ]]; then
  echo "invalid runner identity" >&2
  exit 1
fi
compiler="${CXX:-c++}"
cc_compiler="${CC:-cc}"
compiler_path="$(command -v "$compiler" || true)"
cc_compiler_path="$(command -v "$cc_compiler" || true)"
if [[ -z "$compiler_path" || -z "$cc_compiler_path" ]]; then
  echo "build compiler is unavailable: $compiler" >&2
  exit 1
fi
cmake_path="$(command -v cmake || true)"
ninja_path="$(command -v ninja || true)"
if [[ -z "$cmake_path" || -z "$ninja_path" ]]; then
  echo "CMake and Ninja are required for isolated build storage" >&2
  exit 1
fi
compiler_path="$(realpath "$compiler_path")"
cc_compiler_path="$(realpath "$cc_compiler_path")"
cmake_path="$(realpath "$cmake_path")"
ninja_path="$(realpath "$ninja_path")"
compiler_version="$("$compiler_path" --version)" || {
  echo "could not read build compiler version: $compiler" >&2
  exit 1
}
cc_compiler_version="$("$cc_compiler_path" --version)" || {
  echo "could not read C compiler version: $cc_compiler" >&2
  exit 1
}
cmake_version="$("$cmake_path" --version)" || {
  echo "could not read CMake version" >&2
  exit 1
}
ninja_version="$("$ninja_path" --version)" || {
  echo "could not read Ninja version" >&2
  exit 1
}
z3_version="unavailable"
if command -v pkg-config >/dev/null && pkg-config --exists z3; then
  z3_version="$(pkg-config --modversion z3)" || {
    echo "could not read system Z3 version" >&2
    exit 1
  }
fi
toolchain_material="$(
  printf 'runner=%s\nos=%s\narch=%s\n' "$runner_name" "$runner_os" "$runner_arch"
  printf 'compiler=%s\n%s\n' "$compiler_path" "$compiler_version"
  printf 'c-compiler=%s\n%s\n' "$cc_compiler_path" "$cc_compiler_version"
  printf 'cmake=%s\n%s\n' "$cmake_path" "$cmake_version"
  printf 'ninja=%s\n%s\n' "$ninja_path" "$ninja_version"
  printf 'system-z3=%s\n' "$z3_version"
)"
toolchain_id="$(printf '%s\n' "$toolchain_material" | sha256sum | cut -d ' ' -f 1)"
if [[ ! "$toolchain_id" =~ ^[0-9a-f]{64}$ ]]; then
  echo "could not fingerprint the build toolchain" >&2
  exit 1
fi
if [[ ! -d "$(dirname "$storage")" ]]; then
  echo "build storage volume is unavailable: $storage" >&2
  exit 1
fi
mkdir -p "$storage"
storage_root="$(realpath "$storage")"
expected_target="$storage_root/$revision/$run/$job-$variant/$toolchain_id"
for component in \
  "$storage_root/$revision" \
  "$storage_root/$revision/$run" \
  "$storage_root/$revision/$run/$job-$variant" \
  "$expected_target"; do
  if [[ -L "$component" ]]; then
    echo "build storage path contains an unexpected symlink: $component" >&2
    exit 1
  fi
  mkdir -p "$component"
  if [[ "$(realpath "$component")" != "$component" ]]; then
    echo "build storage path escapes its canonical root: $component" >&2
    exit 1
  fi
done
space_kib="$(df --output=avail "$storage" | tail -n 1)"
if (( space_kib < 20 * 1024 * 1024 )); then
  echo "build storage needs at least 20 GiB free" >&2
  exit 1
fi
target="$(realpath "$expected_target")"
if [[ "$target" != "$expected_target" || "$target" != "$storage_root/"* ]]; then
  echo "build storage target is outside its canonical root" >&2
  exit 1
fi
if [[ -e build || -L build ]]; then
  if [[ "$(realpath build)" != "$target" ]]; then
    echo "existing build path differs; use a clean CI checkout" >&2
    exit 1
  fi
fi
# Invalidate receipts before the reused tree can be exposed to later artifact
# steps. If the outer resource guard refuses this script, workflow conditions
# keep these old receipts ineligible for upload.
if [[ -L "$target/coverage" ]]; then
  echo "coverage report directory must not be a symlink" >&2
  exit 1
fi
rm -f "$target/coverage/coverage-summary.json"
rm -f "$target/quality-audit-report.json"
if [[ ! -e build && ! -L build ]]; then
  ln -s "$target" build
fi
