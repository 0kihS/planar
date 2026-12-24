#!/bin/sh
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
build=${PLANAR_BUILD_DIR:-"$root/build"}
scratch=${TMPDIR:-/tmp}/planar-ipc-tests.$$
mkdir -p "$scratch"
trap 'rm -rf "$scratch"' EXIT HUP INT TERM

${CC:-cc} -std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror \
    ${CFLAGS:-} -I"$root/include" "$root/tests/ipc_client_test.c" \
    -o "$scratch/ipc_client_test" \
    $(pkg-config --cflags --libs wayland-server) ${LDFLAGS:-}
"$scratch/ipc_client_test"
PLANAR_BUILD_DIR="$build" python3 "$root/tests/ipc_integration_test.py"
