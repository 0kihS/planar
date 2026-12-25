#include "popup.h"

#include <stdlib.h>
#include <scenefx/types/wlr_scene.h>
#include <wayland-protocols/xdg-shell-enum.h>

static void popup_commit(struct wl_listener *listener, void *data) {
    (void)data;
    struct planar_popup *popup = wl_container_of(listener, popup, commit);

    if (popup->xdg_popup->base->initial_commit) {
        wlr_xdg_surface_schedule_configure(popup->xdg_popup->base);
    }
}

static void popup_destroy(struct wl_listener *listener, void *data) {
    (void)data;
    struct planar_popup *popup = wl_container_of(listener, popup, destroy);

    wl_list_remove(&popup->commit.link);
    wl_list_remove(&popup->destroy.link);
    popup->xdg_popup->base->data = NULL;
    free(popup);
}

void planar_popup_create(struct wlr_xdg_popup *xdg_popup,
        struct wlr_scene_tree *parent) {
    if (!parent) {
        wl_resource_post_error(xdg_popup->resource,
            XDG_WM_BASE_ERROR_INVALID_POPUP_PARENT, "popup parent has no scene");
        return;
    }

    struct planar_popup *popup = calloc(1, sizeof(*popup));
    if (!popup) {
        wl_resource_post_no_memory(xdg_popup->resource);
        return;
    }
    popup->xdg_popup = xdg_popup;

    popup->commit.notify = popup_commit;
    wl_signal_add(&xdg_popup->base->surface->events.commit, &popup->commit);
    popup->destroy.notify = popup_destroy;
    wl_signal_add(&xdg_popup->events.destroy, &popup->destroy);

    xdg_popup->base->data = wlr_scene_xdg_surface_create(parent,
        xdg_popup->base);
    if (!xdg_popup->base->data) {
        wl_resource_post_no_memory(xdg_popup->resource);
    }
}

void server_new_xdg_popup(struct wl_listener *listener, void *data) {
    (void)listener;
    struct wlr_xdg_popup *xdg_popup = data;

    if (!xdg_popup->parent) {
        return;
    }

    struct wlr_xdg_surface *parent =
        wlr_xdg_surface_try_from_wlr_surface(xdg_popup->parent);
    planar_popup_create(xdg_popup, parent->data);
}
