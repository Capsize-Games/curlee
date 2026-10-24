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
if [[ ! "$run" =~ ^[0-9]+$ || ! "$attempt" =~ ^[0-9]+$ ||
      ! "$job" =~ ^[a-zA-Z0-9_-]+$ || ! "$variant" =~ ^[a-zA-Z0-9_-]+$ ]]; then
  echo "invalid build job identity" >&2
  exit 1
fi
if [[ ! -d "$(dirname "$storage")" ]]; then
  echo "build storage volume is unavailable: $storage" >&2
  exit 1
fi
mkdir -p "$storage/$revision/$run-$attempt/$job-$variant"
space_kib="$(df --output=avail "$storage" | tail -n 1)"
if (( space_kib < 20 * 1024 * 1024 )); then
  echo "build storage needs at least 20 GiB free" >&2
  exit 1
fi
target="$(realpath "$storage/$revision/$run-$attempt/$job-$variant")"
if [[ -e build || -L build ]]; then
  if [[ "$(realpath build)" != "$target" ]]; then
    echo "existing build path differs; use a clean CI checkout" >&2
    exit 1
  fi
else
  ln -s "$target" build
fi
