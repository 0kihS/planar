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

Run directly from the flake with `nix run`. The package installs conventional,
unwrapped binaries and includes the pinned SceneFX subproject. Nix supplies the
runtime library RUNPATH, including SceneFX; graphics driver selection remains
with the host NixOS `hardware.graphics` configuration rather than being overridden
by the package.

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

A development-shell binary can encounter host/Nix graphics-library mismatches.
That is a dev-shell environment issue, not something the default package hides
with forced Mesa paths. When diagnosing it, select one coherent graphics stack
explicitly; do not mix `/run/opengl-driver` with libraries from another glibc
closure. The package itself leaves normal NixOS graphics integration intact.

`nix flake check` builds the package and checks the installed SceneFX linkage.
