# Standalone popup lifecycle regression

`run-popup-lifecycle.sh` builds a small Wayland client and runs it against an isolated headless Planar process. It uses a private runtime directory and process group; it does not connect to or signal an existing compositor.

From a configured Meson build inside the Planar Nix development shell:

```sh
nix develop --offline -c tests/run-popup-lifecycle.sh
```

A different binary and build directory can be supplied for A/B or sanitizer runs:

```sh
tests/run-popup-lifecycle.sh /path/to/planar /path/to/meson-build-dir
```

Set `KEEP_POPUP_TEST_TMP=1` to retain the client, generated protocol sources, and compositor log.

The client performs 32 cycles for each of these cases:

- Create and destroy an XDG popup whose parent is still null. This is legal when another protocol assigns the parent before the initial commit, and used to crash Planar in the global `new_popup` handler.
- Commit an XDG-toplevel popup and destroy either the popup first or its parent first.
- Create and destroy nested XDG popups beneath a committed parent popup.
- Assign a null-parent popup to a layer-shell surface with `zwlr_layer_surface_v1.get_popup`, commit it, and destroy either the popup first or its parent first.

Valid XDG and layer-shell popups must receive configure events. The runner fails on a client error, timeout, compositor crash, or nonzero compositor shutdown. Sanitizer options pass through the environment; LSan needs an appropriate local suppression file for unrelated process-lifetime allocations.

This is protocol creation and cleanup coverage, not pixel-buffer rendering coverage. Meson test registration is intentionally left to the separate test-infrastructure change.
