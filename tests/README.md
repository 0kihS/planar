# Standalone focus transition regression

`run-focus-transitions.sh` builds a small Wayland/X11 client and runs it against isolated Planar processes. It uses private runtime directories, process groups, user/mount/network namespaces, and a private `/tmp/.X11-unix`; it does not connect to or signal an existing compositor or X server.

From a configured Meson build inside the Planar Nix development shell:

```sh
nix develop --offline -c tests/run-focus-transitions.sh
```

A different binary and build directory can be supplied for A/B or sanitizer runs:

```sh
tests/run-focus-transitions.sh /path/to/planar /path/to/meson-build-dir
```

Set `KEEP_FOCUS_TEST_TMP=1` to retain the client, generated protocol sources, and compositor logs. The runner requires `unshare`, `ip`, `Xvfb`, and XCB XTest development files in addition to the normal build tools.

Each scenario starts a fresh compositor and maps two XDG toplevels:

- `switch`: switch to an empty workspace and back, then repeat after explicitly focusing the other window.
- `move-active`: move the focused window with `move_to_workspace`, first leaving a visible fallback and then leaving no visible window.
- `move-direct`: repeat with `move_window_to_workspace` to cover the independent IPC move path.
- `unmap`: unmap the focused toplevel and then the final visible toplevel.
- `layer`: map two keyboard-interactive layer-shell panels, unmap the unfocused panel, then unmap the focused panel and restore toplevel focus.

The X11 backend supplies a real keyboard. The client injects a key through XTest after every transition and checks exactly which surface receives it, alongside Wayland enter/leave, XDG activated state, and server focus where IPC can represent it. The headless backend repeats the transition and activation checks without a keyboard device. Every compositor must remain alive and exit cleanly.

This is standalone protocol/focus coverage, not a physical-input or real-application session test. Meson test registration is intentionally left to the separate test-infrastructure change.
