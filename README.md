Infinite canvas based wayland compositor, based on wlroots. Currently includes support for layer-shell, multiple monitors (but no fractional scaling yet, sorry :c ) toml-based config files, shortcuts, workspaces, server-side decorations, and an IPC interface.

Video of planar in action

https://github.com/user-attachments/assets/aa90a763-7fdd-4c3f-b50a-bfa9ed792923

## Nix

Build the packaged compositor and `planarctl` with:

```sh
nix build
./result/bin/planar
./result/bin/planarctl --help
```

Run directly from the flake with `nix run`. The package includes the pinned
SceneFX subproject and wraps both programs with EGL, GBM, and DRI paths from
the same locked nixpkgs graphics closure, so host `/run/opengl-driver`
selections and inherited loader paths are not mixed into the process.

Planar is a Wayland compositor, not an application that runs inside an
existing Wayland session. Start it from a Linux virtual terminal or a dedicated
session with a suitable `XDG_RUNTIME_DIR`; the user needs permission to access
the seat, input devices, and DRM render nodes. Hardware acceleration depends on
the installed kernel drivers and device permissions. For a deterministic
software-only launch, set `WLR_BACKENDS=headless`,
`WLR_HEADLESS_OUTPUTS=1`, and `WLR_RENDERER_FORCE_SOFTWARE=1`; headless rendering
does not test physical-output scanout. This wlroots build can require access to
`/dev/udmabuf` for its headless software allocator.

For development, the existing shell remains available:

```sh
nix develop
meson setup build
ninja -C build
```

`nix flake check` builds the package and checks the installed SceneFX linkage.
