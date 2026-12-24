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
Or run directly from the flake with `nix run`. 

# Other distros

If you have the prerequisites you can just run 
```sh
meson setup build
ninja -C build
./build/planar
```
