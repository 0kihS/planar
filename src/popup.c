#include "popup.h"
#include "layers.h"
#include <stdlib.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/util/log.h>
#include <scenefx/types/wlr_scene.h>
#include "xdg-shell-protocol.h"

static void remove_listener(struct wl_listener *listener) {
    if (listener->link.prev != NULL) {
        wl_list_remove(&listener->link);
        wl_list_init(&listener->link);
    }
}

static void popup_destroy_scene_tree(struct planar_popup *popup) {
    if (!popup->scene_tree) {
        return;
    }

    struct wlr_scene_tree *scene_tree = popup->scene_tree;
    popup->scene_tree = NULL;
    remove_listener(&popup->scene_tree_destroy);
    if (popup->xdg_popup->base->data == scene_tree) {
        popup->xdg_popup->base->data = NULL;
    }
    wlr_scene_node_destroy(&scene_tree->node);
}

static struct wlr_scene_tree *popup_parent_tree(struct wlr_xdg_popup *xdg_popup) {
    if (!xdg_popup->parent) {
        return NULL;
    }

    struct wlr_xdg_surface *parent =
        wlr_xdg_surface_try_from_wlr_surface(xdg_popup->parent);
    if (parent) {
        return parent->data;
    }

    struct wlr_layer_surface_v1 *layer_surface =
        wlr_layer_surface_v1_try_from_wlr_surface(xdg_popup->parent);
    if (!layer_surface) {
        return NULL;
    }

    struct planar_layer_surface *planar_layer_surface = layer_surface->data;
    if (!planar_layer_surface || !planar_layer_surface->scene_layer_surface) {
        return NULL;
    }
    return planar_layer_surface->scene_layer_surface->tree;
}

static void xdg_popup_scene_tree_destroy(struct wl_listener *listener, void *data) {
    (void)data;
    struct planar_popup *popup = wl_container_of(listener, popup, scene_tree_destroy);
    struct wlr_scene_tree *scene_tree = popup->scene_tree;

    popup->scene_tree = NULL;
    remove_listener(&popup->scene_tree_destroy);
    if (popup->xdg_popup->base->data == scene_tree) {
        popup->xdg_popup->base->data = NULL;
    }
}

static bool popup_create_scene_tree(struct planar_popup *popup) {
    struct wlr_scene_tree *parent_tree = popup_parent_tree(popup->xdg_popup);
    if (!parent_tree) {
        wlr_log(WLR_ERROR, "Cannot create popup scene without a valid parent tree");
        wl_resource_post_error(popup->xdg_popup->base->resource,
            XDG_SURFACE_ERROR_NOT_CONSTRUCTED,
            "xdg_popup has no valid parent scene");
        return false;
    }

    struct wlr_scene_tree *scene_tree =
        wlr_scene_xdg_surface_create(parent_tree, popup->xdg_popup->base);
    if (!scene_tree) {
        wlr_log(WLR_ERROR, "Failed to create popup scene tree");
        wl_resource_post_no_memory(popup->xdg_popup->base->resource);
        return false;
    }

    popup->scene_tree = scene_tree;
    popup->xdg_popup->base->data = scene_tree;
    popup->scene_tree_destroy.notify = xdg_popup_scene_tree_destroy;
    wl_signal_add(&scene_tree->node.events.destroy, &popup->scene_tree_destroy);
    return true;
}

void xdg_popup_commit(struct wl_listener *listener, void *data) {
    (void)data;
    struct planar_popup *popup = wl_container_of(listener, popup, commit);

    if (popup->xdg_popup->base->initial_commit) {
        if (!popup->scene_tree && !popup_create_scene_tree(popup)) {
            return;
        }
        wlr_xdg_surface_schedule_configure(popup->xdg_popup->base);
    }
}

void xdg_popup_destroy(struct wl_listener *listener, void *data) {
    (void)data;
    struct planar_popup *popup = wl_container_of(listener, popup, destroy);

    remove_listener(&popup->commit);
    remove_listener(&popup->destroy);
    popup_destroy_scene_tree(popup);
    free(popup);
}

void server_new_xdg_popup(struct wl_listener *listener, void *data) {
    (void)listener;
    struct wlr_xdg_popup *xdg_popup = data;

    struct planar_popup *popup = calloc(1, sizeof(*popup));
    if (!popup) {
        wlr_log(WLR_ERROR, "Failed to allocate popup");
        wl_resource_post_no_memory(xdg_popup->resource);
        return;
    }
    popup->xdg_popup = xdg_popup;

    popup->commit.notify = xdg_popup_commit;
    wl_signal_add(&xdg_popup->base->surface->events.commit, &popup->commit);

    popup->destroy.notify = xdg_popup_destroy;
    wl_signal_add(&xdg_popup->events.destroy, &popup->destroy);
}
