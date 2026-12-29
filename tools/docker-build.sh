#!/usr/bin/env bash
# Runs build.sh, unchanged, in an Ubuntu 24.04 container, for building on a
# Mac or any machine without WSL/Ubuntu:
#
#   bash tools/docker-build.sh
#
# Output in dist/, as with build.sh. linux/amd64 even on Apple silicon: on
# arm64 the toolchain lacks libclang_rt.builtins-x86_64.a and the link fails.
# Two named volumes keep the payload SDK (/opt) and the boilerplate, toolkit
# and ccache (/root) between runs, so only the first run downloads them:
# STREMIO_SDK_VOLUME and STREMIO_HOME_VOLUME choose other names.
# PS5_PAYLOAD_SDK, BOILERPLATE_DIR and KIT_DIR are passed on when set.

set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

env_args=()
for v in PS5_PAYLOAD_SDK BOILERPLATE_DIR KIT_DIR; do
    [ -n "${!v:-}" ] && env_args+=(-e "$v=${!v}")
done

docker run --rm --platform linux/amd64 \
    -v "$root":/src -w /src \
    -v "${STREMIO_SDK_VOLUME:-stremio-sdk}":/opt \
    -v "${STREMIO_HOME_VOLUME:-stremio-home64}":/root \
    ${env_args[@]+"${env_args[@]}"} \
    ubuntu:24.04 bash -c 'apt-get update -qq && apt-get install -y -qq sudo ca-certificates git >/dev/null &&
        git config --global --add safe.directory "*" && bash build.sh'
