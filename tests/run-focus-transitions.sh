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
if [[ ! -x $planar || ! -x $build_dir/planarctl ]]; then
    printf 'usage: %s [/path/to/planar [/path/to/meson-build-dir]]\n' "$0" >&2
    printf 'Build Planar first, or run this script inside its Nix development shell.\n' >&2
    exit 2
fi

for tool in cc pkg-config wayland-scanner python3 unshare ip Xvfb setsid timeout; do
    if ! command -v "$tool" >/dev/null; then
        printf 'required tool not found: %s\n' "$tool" >&2
        exit 2
    fi
done

work=$(mktemp -d "${TMPDIR:-/tmp}/planar-focus-test.XXXXXX")
chmod 700 "$work"
compositor_pid=
xvfb_pid=

cleanup() {
    local status=$?
    trap - EXIT INT TERM
    if [[ -n $compositor_pid ]]; then
        kill -TERM "$compositor_pid" 2>/dev/null || true
        wait "$compositor_pid" 2>/dev/null || true
    fi
    if [[ -n $xvfb_pid ]]; then
        kill -TERM "$xvfb_pid" 2>/dev/null || true
        wait "$xvfb_pid" 2>/dev/null || true
    fi
    if [[ ${KEEP_FOCUS_TEST_TMP:-0} == 1 ]]; then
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
    -I"$work/generated" "$repo/tests/focus-transitions.c" \
    "$work/generated/xdg-shell-client.c" \
    "$work/generated/wlr-layer-shell-unstable-v1-client.c" \
    -o "$work/focus-transitions" \
    $(pkg-config --cflags --libs wayland-client xcb xcb-xtest)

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

export PATH="$PATH:$work"
cat >"$work/isolated-focus-test" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
ip link set lo up
mount -t tmpfs tmpfs /tmp/.X11-unix
chmod 1777 /tmp/.X11-unix
mkdir -p "$FOCUS_TEST_WORK/home" "$FOCUS_TEST_WORK/runtime-$FOCUS_TEST_BACKEND"
chmod 700 "$FOCUS_TEST_WORK/runtime-$FOCUS_TEST_BACKEND"

Xvfb -displayfd 3 -screen 0 1280x720x24 -nolisten tcp \
    3>"$FOCUS_TEST_WORK/display" 2>"$FOCUS_TEST_WORK/xvfb.log" &
xvfb_pid=$!
planar_pid=
cleanup() {
    local status=$?
    trap - EXIT INT TERM
    if [[ -n $planar_pid ]]; then
        kill -TERM "$planar_pid" 2>/dev/null || true
        wait "$planar_pid" 2>/dev/null || true
    fi
    kill -TERM "$xvfb_pid" 2>/dev/null || true
    wait "$xvfb_pid" 2>/dev/null || true
    exit "$status"
}
trap cleanup EXIT INT TERM

for _ in $(seq 1 100); do
    [[ -s $FOCUS_TEST_WORK/display ]] && break
    kill -0 "$xvfb_pid" 2>/dev/null || break
    sleep 0.05
done
if [[ ! -s $FOCUS_TEST_WORK/display ]]; then
    printf 'Isolated Xvfb did not start.\n' >&2
    cat "$FOCUS_TEST_WORK/xvfb.log" >&2
    exit 1
fi

export HOME="$FOCUS_TEST_WORK/home"
export XDG_RUNTIME_DIR="$FOCUS_TEST_WORK/runtime-$FOCUS_TEST_BACKEND"
export DISPLAY=:$(cat "$FOCUS_TEST_WORK/display")
export WLR_BACKENDS=${FOCUS_TEST_BACKEND}
export WLR_RENDERER_FORCE_SOFTWARE=1
export __EGL_VENDOR_LIBRARY_FILENAMES="$FOCUS_TEST_MESA/share/glvnd/egl_vendor.d/50_mesa.json"
export GBM_BACKENDS_PATH="$FOCUS_TEST_MESA/lib/gbm"
export LIBGL_DRIVERS_PATH="$FOCUS_TEST_MESA/lib/dri"
export LD_LIBRARY_PATH="$FOCUS_TEST_SCENE_DIR${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
unset WAYLAND_DISPLAY PLANAR_SOCKET PLANAR_EVENT_SOCKET
if [[ $FOCUS_TEST_BACKEND == x11 ]]; then
    export WLR_X11_OUTPUTS=1
else
    export WLR_HEADLESS_OUTPUTS=1
    unset DISPLAY
fi

status=0
for mode in switch move-active move-direct unmap layer; do
    printf 'RUN %s %s\n' "$FOCUS_TEST_BACKEND" "$mode"
    rm -f "$XDG_RUNTIME_DIR"/planar.*.sock
    log="$FOCUS_TEST_WORK/planar-$FOCUS_TEST_BACKEND-$mode.log"
    setsid "$FOCUS_TEST_PLANAR" >"$log" 2>&1 &
    planar_pid=$!
    socket=
    for _ in $(seq 1 100); do
        kill -0 "$planar_pid" 2>/dev/null || break
        socket=$(find "$XDG_RUNTIME_DIR" -maxdepth 1 -type s -name 'planar.*.sock' \
            ! -name '*.event.sock' -print -quit)
        [[ -n $socket ]] && break
        sleep 0.05
    done
    if [[ -z $socket ]]; then
        printf 'Compositor did not create an IPC socket for %s.\n' "$mode" >&2
        cat "$log" >&2
        exit 1
    fi
    export WAYLAND_DISPLAY=$(basename "$socket")
    export WAYLAND_DISPLAY=${WAYLAND_DISPLAY#planar.}
    export WAYLAND_DISPLAY=${WAYLAND_DISPLAY%.sock}
    if [[ $FOCUS_TEST_BACKEND == x11 ]]; then
        export PLANAR_FOCUS_REQUIRE_KEYBOARD=1
    else
        unset PLANAR_FOCUS_REQUIRE_KEYBOARD
    fi
    mode_status=0
    timeout 20s "$FOCUS_TEST_CLIENT" "$mode" || mode_status=$?
    kill -TERM "$planar_pid" 2>/dev/null || true
    set +e
    wait "$planar_pid"
    planar_status=$?
    set -e
    planar_pid=
    if ((mode_status != 0 || planar_status != 0)); then
        printf '%s %s failed with client status %s and compositor status %s.\n' \
            "$FOCUS_TEST_BACKEND" "$mode" "$mode_status" "$planar_status" >&2
        cat "$log" >&2
        status=$((mode_status != 0 ? mode_status : planar_status))
    fi
done
if ((status != 0)); then
    exit "$status"
fi
EOF
chmod +x "$work/isolated-focus-test"

export FOCUS_TEST_WORK="$work"
export FOCUS_TEST_CLIENT="$work/focus-transitions"
export FOCUS_TEST_PLANAR="$planar"
export FOCUS_TEST_PLANARCTL="$build_dir/planarctl"
export FOCUS_TEST_SCENE_DIR="$build_dir/subprojects/scenefx"
export FOCUS_TEST_MESA="$mesa"

for backend in x11 headless; do
    export FOCUS_TEST_BACKEND="$backend"
    timeout 150s unshare --user --map-root-user --mount --net --fork \
        "$work/isolated-focus-test"
done

printf 'All focus transition checks passed on X11 and headless backends.\n'
