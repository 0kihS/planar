#!/usr/bin/env bash
set -euo pipefail

repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
planar=${1:-"$repo/build/planar"}
build_dir=${2:-"$repo/build"}

if [[ $planar != /* ]]; then
    planar="$repo/$planar"
fi
if [[ $build_dir != /* ]]; then
    build_dir="$repo/$build_dir"
fi
if [[ ! -x $planar ]]; then
    printf 'usage: %s [/path/to/planar [/path/to/meson-build-dir]]\n' "$0" >&2
    printf 'Build Planar first, or run this script inside its Nix development shell.\n' >&2
    exit 2
fi

for tool in cc pkg-config wayland-scanner python3 setsid timeout; do
    if ! command -v "$tool" >/dev/null; then
        printf 'required tool not found: %s\n' "$tool" >&2
        exit 2
    fi
done

work=$(mktemp -d "${TMPDIR:-/tmp}/planar-popup-test.XXXXXX")
chmod 700 "$work"
compositor_pid=

cleanup() {
    local status=$?
    trap - EXIT INT TERM
    if [[ -n $compositor_pid ]]; then
        kill -TERM -- "-$compositor_pid" 2>/dev/null || true
        kill -TERM "$compositor_pid" 2>/dev/null || true
        wait "$compositor_pid" 2>/dev/null || true
    fi
    if [[ ${KEEP_POPUP_TEST_TMP:-0} == 1 ]]; then
        printf 'test artifacts: %s\n' "$work" >&2
    else
        rm -rf -- "$work"
    fi
    exit "$status"
}
trap cleanup EXIT INT TERM

mkdir -p "$work/generated" "$work/home" "$work/runtime"
chmod 700 "$work/runtime"
protocols=$(pkg-config --variable=pkgdatadir wayland-protocols)
scanner=$(command -v wayland-scanner)
"$scanner" client-header "$protocols/stable/xdg-shell/xdg-shell.xml" \
    "$work/generated/xdg-shell-client.h"
"$scanner" private-code "$protocols/stable/xdg-shell/xdg-shell.xml" \
    "$work/generated/xdg-shell-client.c"
"$scanner" client-header "$repo/protocols/wlr-layer-shell-unstable-v1.xml" \
    "$work/generated/wlr-layer-shell-unstable-v1-client.h"
"$scanner" private-code "$repo/protocols/wlr-layer-shell-unstable-v1.xml" \
    "$work/generated/wlr-layer-shell-unstable-v1-client.c"

# pkg-config deliberately supplies target flags; ignore host shell flag variables.
# shellcheck disable=SC2046
env -u NIX_CFLAGS_COMPILE -u NIX_LDFLAGS cc \
    -std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror \
    -I"$work/generated" "$repo/tests/popup-lifecycle.c" \
    "$work/generated/xdg-shell-client.c" \
    "$work/generated/wlr-layer-shell-unstable-v1-client.c" \
    -o "$work/popup-lifecycle" \
    $(pkg-config --cflags --libs wayland-client)

mapfile -t mesa_paths < <(python3 - <<'PY'
import os

paths = set()
for variable in ("NIX_LDFLAGS", "NIX_CFLAGS_LINK", "LIBRARY_PATH"):
    for entry in os.environ.get(variable, "").split():
        if entry.startswith("-L"):
            entry = entry[2:]
        if "mesa-" not in entry:
            continue
        candidate = entry.rstrip("/")
        if candidate.endswith("/lib"):
            candidate = candidate[:-4]
        if os.path.isfile(candidate + "/share/glvnd/egl_vendor.d/50_mesa.json"):
            paths.add(candidate)
for path in sorted(paths):
    print(path)
PY
)
if ((${#mesa_paths[@]} == 0)); then
    printf 'Could not locate Mesa EGL/GBM drivers in the active build environment.\n' >&2
    printf 'Run inside the Planar Nix development shell or set LIBRARY_PATH accordingly.\n' >&2
    exit 2
fi
mesa=${mesa_paths[0]}

scene_dir="$build_dir/subprojects/scenefx"
export LD_LIBRARY_PATH="$scene_dir${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export HOME="$work/home"
export XDG_RUNTIME_DIR="$work/runtime"
export WLR_BACKENDS=headless
export WLR_HEADLESS_OUTPUTS=1
export WLR_RENDERER_FORCE_SOFTWARE=1
export __EGL_VENDOR_LIBRARY_FILENAMES="$mesa/share/glvnd/egl_vendor.d/50_mesa.json"
export GBM_BACKENDS_PATH="$mesa/lib/gbm"
export LIBGL_DRIVERS_PATH="$mesa/lib/dri"
unset WAYLAND_DISPLAY DISPLAY PLANAR_SOCKET PLANAR_EVENT_SOCKET

setsid "$planar" >"$work/planar.log" 2>&1 &
compositor_pid=$!

socket=
for _ in $(seq 1 100); do
    if ! kill -0 "$compositor_pid" 2>/dev/null; then
        break
    fi
    socket=$(find "$work/runtime" -maxdepth 1 -type s -name 'wayland-*' -print -quit)
    if [[ -n $socket ]]; then
        break
    fi
    sleep 0.05
done
if [[ -z $socket ]]; then
    printf 'Headless compositor did not create a Wayland socket.\n' >&2
    cat "$work/planar.log" >&2
    exit 1
fi
export WAYLAND_DISPLAY=${socket##*/}

client_status=0
timeout 20s "$work/popup-lifecycle" || client_status=$?
sleep 0.1
if ! kill -0 "$compositor_pid" 2>/dev/null; then
    wait "$compositor_pid" || compositor_status=$?
    compositor_status=${compositor_status:-0}
    printf 'Compositor exited during the test with status %s.\n' "$compositor_status" >&2
    cat "$work/planar.log" >&2
    exit 1
fi
if ((client_status != 0)); then
    printf 'Popup lifecycle client failed with status %s.\n' "$client_status" >&2
    cat "$work/planar.log" >&2
    exit "$client_status"
fi

kill -TERM "$compositor_pid"
set +e
wait "$compositor_pid"
compositor_status=$?
set -e
compositor_pid=
if ((compositor_status != 0)); then
    printf 'Compositor shutdown failed with status %s.\n' "$compositor_status" >&2
    cat "$work/planar.log" >&2
    exit 1
fi

printf 'Headless compositor remained alive and shut down cleanly.\n'
