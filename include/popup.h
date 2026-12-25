#ifndef PLANAR_POPUP_H
#define PLANAR_POPUP_H

#include <wayland-server-core.h>
#include <wlr/types/wlr_xdg_shell.h>

struct wlr_scene_tree;

struct planar_popup {
    struct wlr_xdg_popup *xdg_popup;
    struct wl_listener commit;
    struct wl_listener destroy;
};

void planar_popup_create(struct wlr_xdg_popup *xdg_popup,
    struct wlr_scene_tree *parent);
void server_new_xdg_popup(struct wl_listener *listener, void *data);

#endif
