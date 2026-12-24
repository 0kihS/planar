#include "decoration.h"
#include "popup.h"
#include "server.h"
#include "toplevel.h"
#include "workspaces.h"

#include <scenefx/types/wlr_scene.h>
#include <json-c/json.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#define CYCLES 1000

struct wlr_xdg_surface *wlr_xdg_surface_try_from_wlr_surface(
        struct wlr_surface *surface) {
    struct wlr_xdg_surface *base = surface->data;
    while (base && base->role == WLR_XDG_SURFACE_ROLE_POPUP) {
        struct wlr_xdg_popup *popup = base->popup;
        base = popup && popup->parent ? popup->parent->data : NULL;
    }
    return base;
}

bool selection_remove(struct planar_server *server, struct planar_toplevel *toplevel) {
    (void)server;
    (void)toplevel;
    return false;
}

bool selection_contains(struct planar_server *server, struct planar_toplevel *toplevel) {
    (void)server;
    (void)toplevel;
    return false;
}

void group_remove_toplevel_from_any(struct planar_server *server,
        struct planar_toplevel *toplevel) {
    (void)server;
    (void)toplevel;
}

const float *selection_get_color(void) {
    static const float color[4] = {0.0f, 0.85f, 0.85f, 1.0f};
    return color;
}

bool window_rules_has_nodecoration(struct planar_server *server, const char *app_id) {
    (void)server;
    (void)app_id;
    return false;
}

bool window_rules_has_ontop(struct planar_server *server, const char *app_id) {
    (void)server;
    (void)app_id;
    return false;
}

void ipc_broadcast_json_event(struct planar_server *server, const char *event_type,
        struct json_object *object) {
    (void)server;
    (void)event_type;
    (void)object;
}

struct fixture {
    struct wlr_scene *scene;
    struct planar_workspace workspace;
    struct planar_server server;
};

static void fixture_init(struct fixture *fixture) {
    *fixture = (struct fixture){
        .scene = wlr_scene_create(),
        .server.settings.border_width = 4,
    };
    assert(fixture->scene);
    fixture->workspace.scene_tree = wlr_scene_tree_create(&fixture->scene->tree);
    fixture->workspace.scale = 1.0;
    wl_list_init(&fixture->workspace.toplevels);
    fixture->server.active_workspace = &fixture->workspace;
    wl_list_init(&fixture->server.selected_toplevels);
    wl_list_init(&fixture->server.groups);
    wl_list_init(&fixture->server.workspaces);
    wl_list_insert(&fixture->server.workspaces, &fixture->workspace.link);
    fixture->scene->restack_xwayland_surfaces = false;
}

static void fixture_finish(struct fixture *fixture) {
    assert(wl_list_empty(&fixture->workspace.scene_tree->children));
    wl_list_remove(&fixture->workspace.link);
    wlr_scene_node_destroy(&fixture->scene->tree.node);
}

static void init_surface(struct wlr_surface *surface) {
    *surface = (struct wlr_surface){0};
    wlr_addon_set_init(&surface->addons);
    wl_list_init(&surface->cached);
    wl_list_init(&surface->current_outputs);
    wl_list_init(&surface->WLR_PRIVATE.synced);
    wl_list_init(&surface->current.subsurfaces_below);
    wl_list_init(&surface->current.subsurfaces_above);
    wl_list_init(&surface->current.frame_callback_list);
    wl_array_init(&surface->current.synced);
    wl_array_init(&surface->pending.synced);
    pixman_region32_init(&surface->opaque_region);
    pixman_region32_init(&surface->input_region);
    pixman_region32_init(&surface->buffer_damage);
    pixman_region32_init(&surface->current.surface_damage);
    pixman_region32_init(&surface->current.buffer_damage);
    pixman_region32_init(&surface->current.opaque);
    pixman_region32_init(&surface->current.input);
    surface->current.scale = 1;
    surface->pending.scale = 1;
    wl_signal_init(&surface->events.client_commit);
    wl_signal_init(&surface->events.commit);
    wl_signal_init(&surface->events.map);
    wl_signal_init(&surface->events.unmap);
    wl_signal_init(&surface->events.destroy);
    wl_signal_init(&surface->events.new_subsurface);
}

static void init_xdg_surface(struct wlr_xdg_surface *base,
        struct wlr_surface *surface, enum wlr_xdg_surface_role role) {
    *base = (struct wlr_xdg_surface){
        .surface = surface,
        .role = role,
    };
    wl_list_init(&base->popups);
    wl_list_init(&base->configure_list);
    wl_signal_init(&base->events.destroy);
    wl_signal_init(&base->events.ping_timeout);
    wl_signal_init(&base->events.new_popup);
    wl_signal_init(&base->events.configure);
    wl_signal_init(&base->events.ack_configure);
}

static void init_toplevel(struct wlr_xdg_toplevel *toplevel,
        struct wlr_xdg_surface *base) {
    *toplevel = (struct wlr_xdg_toplevel){.base = base};
    base->toplevel = toplevel;
    wl_signal_init(&toplevel->events.destroy);
    wl_signal_init(&toplevel->events.request_maximize);
    wl_signal_init(&toplevel->events.request_fullscreen);
    wl_signal_init(&toplevel->events.request_minimize);
    wl_signal_init(&toplevel->events.request_move);
    wl_signal_init(&toplevel->events.request_resize);
    wl_signal_init(&toplevel->events.request_show_window_menu);
    wl_signal_init(&toplevel->events.set_parent);
    wl_signal_init(&toplevel->events.set_title);
    wl_signal_init(&toplevel->events.set_app_id);
}

static void finish_surface(struct wlr_surface *surface) {
    assert(wl_list_empty(&surface->events.destroy.listener_list));
    assert(wl_list_empty(&surface->events.commit.listener_list));
    assert(wl_list_empty(&surface->events.map.listener_list));
    assert(wl_list_empty(&surface->events.unmap.listener_list));
    assert(wl_list_empty(&surface->events.new_subsurface.listener_list));
    assert(wl_list_empty(&surface->WLR_PRIVATE.synced));
    assert(wl_list_empty(&surface->addons.WLR_PRIVATE.addons));
    wl_array_release(&surface->current.synced);
    wl_array_release(&surface->pending.synced);
    pixman_region32_fini(&surface->current.input);
    pixman_region32_fini(&surface->current.opaque);
    pixman_region32_fini(&surface->current.buffer_damage);
    pixman_region32_fini(&surface->current.surface_damage);
    pixman_region32_fini(&surface->buffer_damage);
    pixman_region32_fini(&surface->input_region);
    pixman_region32_fini(&surface->opaque_region);
}

static void assert_global_position(struct wlr_scene_node *node, int expected_x,
        int expected_y) {
    int x, y;
    wlr_scene_node_coords(node, &x, &y);
    assert(x == expected_x && y == expected_y);
}

static void test_xdg_cycle(struct fixture *fixture) {
    struct wlr_surface surface;
    init_surface(&surface);
    struct wlr_xdg_surface base;
    init_xdg_surface(&base, &surface, WLR_XDG_SURFACE_ROLE_TOPLEVEL);
    struct wlr_xdg_toplevel toplevel;
    init_toplevel(&toplevel, &base);
    surface.data = &base;

    server_new_xdg_toplevel(&fixture->server.new_xdg_toplevel, &toplevel);
    struct wlr_scene_tree *container = base.data;
    assert(container->node.parent == fixture->workspace.scene_tree);
    wl_signal_emit_mutable(&toplevel.events.destroy, NULL);
    assert(base.data == NULL);
    wl_signal_emit_mutable(&base.events.destroy, NULL);
    wl_signal_emit_mutable(&surface.events.destroy, NULL);
    finish_surface(&surface);
}

static void test_xdg_leak(struct fixture *fixture) {
    for (int i = 0; i < CYCLES; i++) {
        test_xdg_cycle(fixture);
        int retained = wl_list_length(&fixture->workspace.scene_tree->children);
        if (retained != 0) {
            fprintf(stderr, "XDG teardown retained %d scene trees after cycle %d\n",
                retained, i + 1);
            abort();
        }
    }
}

#if WLR_HAS_XWAYLAND
static void init_xwayland(struct wlr_xwayland_surface *surface, bool override_redirect) {
    *surface = (struct wlr_xwayland_surface){.override_redirect = override_redirect};
    wl_list_init(&surface->children);
    wl_signal_init(&surface->events.associate);
    wl_signal_init(&surface->events.dissociate);
    wl_signal_init(&surface->events.destroy);
    wl_signal_init(&surface->events.request_move);
    wl_signal_init(&surface->events.request_resize);
    wl_signal_init(&surface->events.request_maximize);
    wl_signal_init(&surface->events.request_fullscreen);
    wl_signal_init(&surface->events.request_configure);
    wl_signal_init(&surface->events.request_activate);
    wl_signal_init(&surface->events.request_close);
    wl_signal_init(&surface->events.set_geometry);
}

static void test_xwayland_leak_and_child(struct fixture *fixture) {
    for (int i = 0; i < CYCLES; i++) {
        struct wlr_xwayland_surface parent, child;
        init_xwayland(&parent, false);
        init_xwayland(&child, true);
        struct wlr_surface child_surface;
        init_surface(&child_surface);
        child_surface.mapped = true;
        child.surface = &child_surface;
        child.parent = &parent;
        child.x = 73;
        child.y = 54;
        wl_list_insert(&parent.children, &child.parent_link);
        server_new_xwayland_surface(&fixture->server.new_xwayland_surface, &parent);
        server_new_xwayland_surface(&fixture->server.new_xwayland_surface, &child);
        struct planar_toplevel *toplevel = parent.data;
        wl_list_insert(&fixture->workspace.toplevels, &toplevel->link);
        toplevel->listed = true;
        toplevel->logical_x = 70;
        toplevel->logical_y = 50;
        toplevel->scene_tree = wlr_scene_tree_create(toplevel->container);
        toplevel->decoration = decoration_create(toplevel);
        assert(toplevel->decoration);
        wlr_scene_node_set_position(&toplevel->container->node, 70, 50);
        wl_signal_emit_mutable(&child.events.associate, NULL);
        struct wlr_scene_tree *child_tree = wl_container_of(
            toplevel->container->children.prev, child_tree, node.link);
        assert(child_tree->node.parent == toplevel->container);
        assert_global_position(&child_tree->node, 73, 54);

        wl_signal_emit_mutable(&parent.events.destroy, NULL);
        assert(child_tree->node.parent == fixture->workspace.scene_tree);
        assert_global_position(&child_tree->node, 73, 54);
        child.parent = NULL;
        wl_list_remove(&child.parent_link);

        wl_signal_emit_mutable(&child.events.destroy, NULL);
        wl_signal_emit_mutable(&child_surface.events.destroy, NULL);
        assert(wl_list_empty(&fixture->workspace.scene_tree->children));
        finish_surface(&child_surface);
        int retained = wl_list_length(&fixture->workspace.scene_tree->children);
        if (retained != 0) {
            fprintf(stderr, "XWayland teardown retained %d scene trees after cycle %d\n",
                retained, i + 1);
            abort();
        }
    }
}
#endif

int main(void) {
    struct fixture fixture;
    fixture_init(&fixture);
    test_xdg_leak(&fixture);
#if WLR_HAS_XWAYLAND
    test_xwayland_leak_and_child(&fixture);
#endif
    fixture_finish(&fixture);
    puts("toplevel lifetime: ok");
    return EXIT_SUCCESS;
}
