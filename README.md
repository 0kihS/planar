Infinite canvas based wayland compositor, based on wlroots. Currently includes support for layer-shell, multiple monitors (but no fractional scaling yet, sorry :c ) toml-based config files, shortcuts, workspaces, server-side decorations, and an IPC interface.

Video of planar in action

https://github.com/user-attachments/assets/aa90a763-7fdd-4c3f-b50a-bfa9ed792923

## Group navigation

Shift-click windows or drag a selection box, then run `planarctl group_selection`.
Use `planarctl group fit` to center the focused group on the output under the
pointer. Planar adjusts the zoom within your configured limits and leaves a
margin when space allows.

`planarctl group focus right` jumps to a group to the right on this workspace.
Use `left`, `up` and `down` for the other directions. Navigation starts at the
center of the focused group, the focused window if ungrouped, or the viewport
if neither has focus. It considers group centers within 45° of the direction,
favoring nearby, aligned groups. At the edge the view stays put.

Each jump focuses the most recently focused member. Use `planarctl get groups`
to find an ID and `planarctl group fit <id>` to jump directly across workspaces.

Example bindings for your TOML config

```toml
[keybinds]
"Super+g" = "@group_selection"
"Super+f" = "@group fit"
"Super+Right" = "@group focus right"
"Super+Left" = "@group focus left"
"Super+Up" = "@group focus up"
"Super+Down" = "@group focus down"
```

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
