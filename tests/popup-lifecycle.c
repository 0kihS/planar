#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wayland-client.h>

#include "wlr-layer-shell-unstable-v1-client.h"
#include "xdg-shell-client.h"

#define POPUP_CYCLES 32

struct client_state {
    struct wl_compositor *compositor;
    struct xdg_wm_base *wm_base;
    struct zwlr_layer_shell_v1 *layer_shell;
    int failed;
};

struct surface_state {
    struct client_state *client;
    struct wl_surface *surface;
    struct xdg_surface *xdg_surface;
    struct xdg_toplevel *toplevel;
    struct zwlr_layer_surface_v1 *layer_surface;
    int configure_received;
};

static void registry_global(void *data, struct wl_registry *registry,
        uint32_t name, const char *interface, uint32_t version) {
    struct client_state *client = data;
    if (strcmp(interface, wl_compositor_interface.name) == 0) {
        client->compositor = wl_registry_bind(registry, name,
            &wl_compositor_interface, 4);
    } else if (strcmp(interface, xdg_wm_base_interface.name) == 0) {
        client->wm_base = wl_registry_bind(registry, name,
            &xdg_wm_base_interface, 1);
    } else if (strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0) {
        client->layer_shell = wl_registry_bind(registry, name,
            &zwlr_layer_shell_v1_interface, 4);
    }
    (void)version;
}

static void registry_global_remove(void *data, struct wl_registry *registry,
        uint32_t name) {
    (void)data;
    (void)registry;
    (void)name;
}

static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

static void wm_base_ping(void *data, struct xdg_wm_base *wm_base,
        uint32_t serial) {
    (void)data;
    xdg_wm_base_pong(wm_base, serial);
}

static const struct xdg_wm_base_listener wm_base_listener = {
    .ping = wm_base_ping,
};

static void xdg_surface_configure(void *data, struct xdg_surface *xdg_surface,
        uint32_t serial) {
    struct surface_state *state = data;
    state->configure_received = 1;
    xdg_surface_ack_configure(xdg_surface, serial);
}

static const struct xdg_surface_listener xdg_surface_listener = {
    .configure = xdg_surface_configure,
};

static void toplevel_configure(void *data, struct xdg_toplevel *toplevel,
        int32_t width, int32_t height, struct wl_array *states) {
    (void)data;
    (void)toplevel;
    (void)width;
    (void)height;
    (void)states;
}

static void toplevel_close(void *data, struct xdg_toplevel *toplevel) {
    struct surface_state *state = data;
    (void)toplevel;
    state->client->failed = 1;
    fprintf(stderr, "unexpected toplevel close\n");
}

static void toplevel_configure_bounds(void *data,
        struct xdg_toplevel *toplevel, int32_t width, int32_t height) {
    (void)data;
    (void)toplevel;
    (void)width;
    (void)height;
}

static void toplevel_wm_capabilities(void *data,
        struct xdg_toplevel *toplevel, struct wl_array *capabilities) {
    (void)data;
    (void)toplevel;
    (void)capabilities;
}

static const struct xdg_toplevel_listener toplevel_listener = {
    .configure = toplevel_configure,
    .close = toplevel_close,
    .configure_bounds = toplevel_configure_bounds,
    .wm_capabilities = toplevel_wm_capabilities,
};

static void layer_surface_configure(void *data,
        struct zwlr_layer_surface_v1 *layer_surface, uint32_t serial,
        uint32_t width, uint32_t height) {
    struct surface_state *state = data;
    (void)width;
    (void)height;
    state->configure_received = 1;
    zwlr_layer_surface_v1_ack_configure(layer_surface, serial);
}

static void layer_surface_closed(void *data,
        struct zwlr_layer_surface_v1 *layer_surface) {
    struct surface_state *state = data;
    (void)layer_surface;
    state->client->failed = 1;
    fprintf(stderr, "unexpected layer surface close\n");
}

static const struct zwlr_layer_surface_v1_listener layer_surface_listener = {
    .configure = layer_surface_configure,
    .closed = layer_surface_closed,
};

static void popup_configure(void *data, struct xdg_popup *popup,
        int32_t x, int32_t y, int32_t width, int32_t height) {
    (void)data;
    (void)popup;
    (void)x;
    (void)y;
    (void)width;
    (void)height;
}

static void popup_done(void *data, struct xdg_popup *popup) {
    (void)data;
    (void)popup;
}

static void popup_repositioned(void *data, struct xdg_popup *popup,
        uint32_t token) {
    (void)data;
    (void)popup;
    (void)token;
}

static const struct xdg_popup_listener popup_listener = {
    .configure = popup_configure,
    .popup_done = popup_done,
    .repositioned = popup_repositioned,
};

static int roundtrip(struct wl_display *display, struct client_state *client) {
    if (wl_display_roundtrip(display) < 0 || client->failed) {
        fprintf(stderr, "Wayland roundtrip failed: %s\n",
            strerror(errno));
        return -1;
    }
    return 0;
}

static struct xdg_positioner *create_positioner(struct client_state *client) {
    struct xdg_positioner *positioner =
        xdg_wm_base_create_positioner(client->wm_base);
    if (!positioner) {
        return NULL;
    }
    xdg_positioner_set_size(positioner, 80, 40);
    xdg_positioner_set_anchor_rect(positioner, 0, 0, 200, 30);
    xdg_positioner_set_anchor(positioner, XDG_POSITIONER_ANCHOR_BOTTOM);
    xdg_positioner_set_gravity(positioner, XDG_POSITIONER_GRAVITY_TOP);
    return positioner;
}

static struct xdg_popup *create_popup(struct client_state *client,
        struct surface_state *state, struct xdg_surface *parent) {
    state->surface = wl_compositor_create_surface(client->compositor);
    state->xdg_surface = xdg_wm_base_get_xdg_surface(client->wm_base,
        state->surface);
    if (!state->surface || !state->xdg_surface) {
        return NULL;
    }
    xdg_surface_add_listener(state->xdg_surface, &xdg_surface_listener, state);

    struct xdg_positioner *positioner = create_positioner(client);
    if (!positioner) {
        return NULL;
    }
    struct xdg_popup *popup = xdg_surface_get_popup(state->xdg_surface,
        parent, positioner);
    xdg_positioner_destroy(positioner);
    if (!popup) {
        return NULL;
    }
    xdg_popup_add_listener(popup, &popup_listener, state);
    return popup;
}

static void destroy_popup(struct xdg_popup *popup, struct surface_state *state) {
    xdg_popup_destroy(popup);
    xdg_surface_destroy(state->xdg_surface);
    wl_surface_destroy(state->surface);
    memset(state, 0, sizeof(*state));
}

static int test_uncommitted_null_parent(struct wl_display *display,
        struct client_state *client) {
    for (int i = 0; i < POPUP_CYCLES; i++) {
        struct surface_state state = { .client = client };
        struct xdg_popup *popup = create_popup(client, &state, NULL);
        if (!popup || roundtrip(display, client) < 0) {
            return -1;
        }
        destroy_popup(popup, &state);
        if (roundtrip(display, client) < 0) {
            return -1;
        }
    }
    return 0;
}

static int create_xdg_parent(struct wl_display *display,
        struct client_state *client, struct surface_state *parent) {
    parent->client = client;
    parent->surface = wl_compositor_create_surface(client->compositor);
    parent->xdg_surface = xdg_wm_base_get_xdg_surface(client->wm_base,
        parent->surface);
    parent->toplevel = xdg_surface_get_toplevel(parent->xdg_surface);
    if (!parent->surface || !parent->xdg_surface || !parent->toplevel) {
        return -1;
    }
    xdg_surface_add_listener(parent->xdg_surface, &xdg_surface_listener, parent);
    xdg_toplevel_add_listener(parent->toplevel, &toplevel_listener, parent);
    wl_surface_commit(parent->surface);
    return roundtrip(display, client);
}

static void destroy_xdg_parent(struct surface_state *parent) {
    xdg_toplevel_destroy(parent->toplevel);
    xdg_surface_destroy(parent->xdg_surface);
    wl_surface_destroy(parent->surface);
    memset(parent, 0, sizeof(*parent));
}

static int test_xdg_popup(struct wl_display *display,
        struct client_state *client) {
    for (int i = 0; i < POPUP_CYCLES; i++) {
        struct surface_state parent = {0};
        if (create_xdg_parent(display, client, &parent) < 0) {
            return -1;
        }

        struct surface_state popup_state = { .client = client };
        struct xdg_popup *popup = create_popup(client, &popup_state,
            parent.xdg_surface);
        if (!popup) {
            return -1;
        }
        wl_surface_commit(popup_state.surface);
        if (roundtrip(display, client) < 0 ||
                !popup_state.configure_received) {
            fprintf(stderr, "XDG popup did not receive configure at cycle %d\n", i);
            return -1;
        }

        if (i % 2 == 0) {
            destroy_popup(popup, &popup_state);
            destroy_xdg_parent(&parent);
        } else {
            destroy_xdg_parent(&parent);
        }
        if (roundtrip(display, client) < 0) {
            return -1;
        }
    }
    return 0;
}

static int test_nested_popup(struct wl_display *display,
        struct client_state *client) {
    struct surface_state parent = {0};
    if (create_xdg_parent(display, client, &parent) < 0) {
        return -1;
    }
    struct surface_state first_state = { .client = client };
    struct xdg_popup *first = create_popup(client, &first_state,
        parent.xdg_surface);
    if (!first) {
        return -1;
    }
    wl_surface_commit(first_state.surface);
    if (roundtrip(display, client) < 0 || !first_state.configure_received) {
        return -1;
    }

    for (int i = 0; i < POPUP_CYCLES; i++) {
        struct surface_state nested_state = { .client = client };
        struct xdg_popup *nested = create_popup(client, &nested_state,
            first_state.xdg_surface);
        if (!nested) {
            return -1;
        }
        wl_surface_commit(nested_state.surface);
        if (roundtrip(display, client) < 0 ||
                !nested_state.configure_received) {
            fprintf(stderr, "nested popup did not configure at cycle %d\n", i);
            return -1;
        }
        destroy_popup(nested, &nested_state);
        if (roundtrip(display, client) < 0) {
            return -1;
        }
    }

    destroy_popup(first, &first_state);
    destroy_xdg_parent(&parent);
    return roundtrip(display, client);
}

static int test_layer_popup(struct wl_display *display,
        struct client_state *client) {
    struct surface_state parent = { .client = client };
    parent.surface = wl_compositor_create_surface(client->compositor);
    parent.layer_surface = zwlr_layer_shell_v1_get_layer_surface(
        client->layer_shell, parent.surface, NULL,
        ZWLR_LAYER_SHELL_V1_LAYER_TOP, "planar-popup-test");
    if (!parent.surface || !parent.layer_surface) {
        return -1;
    }
    zwlr_layer_surface_v1_add_listener(parent.layer_surface,
        &layer_surface_listener, &parent);
    zwlr_layer_surface_v1_set_size(parent.layer_surface, 200, 30);
    zwlr_layer_surface_v1_set_anchor(parent.layer_surface,
        ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP);
    wl_surface_commit(parent.surface);
    if (roundtrip(display, client) < 0 || !parent.configure_received) {
        fprintf(stderr, "layer parent did not receive configure\n");
        return -1;
    }

    for (int i = 0; i < POPUP_CYCLES; i++) {
        struct surface_state popup_state = { .client = client };
        struct xdg_popup *popup = create_popup(client, &popup_state, NULL);
        if (!popup) {
            return -1;
        }
        zwlr_layer_surface_v1_get_popup(parent.layer_surface, popup);
        wl_surface_commit(popup_state.surface);
        if (roundtrip(display, client) < 0 ||
                !popup_state.configure_received) {
            fprintf(stderr, "layer popup did not receive configure at cycle %d\n", i);
            return -1;
        }
        if (i % 2 == 0) {
            destroy_popup(popup, &popup_state);
        } else {
            zwlr_layer_surface_v1_destroy(parent.layer_surface);
            wl_surface_destroy(parent.surface);
            memset(&parent, 0, sizeof(parent));
            if (roundtrip(display, client) < 0) {
                return -1;
            }

            parent.client = client;
            parent.surface = wl_compositor_create_surface(client->compositor);
            parent.layer_surface = zwlr_layer_shell_v1_get_layer_surface(
                client->layer_shell, parent.surface, NULL,
                ZWLR_LAYER_SHELL_V1_LAYER_TOP, "planar-popup-test");
            if (!parent.surface || !parent.layer_surface) {
                return -1;
            }
            zwlr_layer_surface_v1_add_listener(parent.layer_surface,
                &layer_surface_listener, &parent);
            zwlr_layer_surface_v1_set_size(parent.layer_surface, 200, 30);
            zwlr_layer_surface_v1_set_anchor(parent.layer_surface,
                ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP);
            wl_surface_commit(parent.surface);
            if (roundtrip(display, client) < 0 ||
                    !parent.configure_received) {
                fprintf(stderr, "replacement layer parent did not configure\n");
                return -1;
            }
        }
        if (roundtrip(display, client) < 0) {
            return -1;
        }
    }

    if (parent.layer_surface) {
        zwlr_layer_surface_v1_destroy(parent.layer_surface);
    }
    if (parent.surface) {
        wl_surface_destroy(parent.surface);
    }
    return roundtrip(display, client);
}

int main(void) {
    struct wl_display *display = wl_display_connect(NULL);
    if (!display) {
        fprintf(stderr, "wl_display_connect failed: %s\n", strerror(errno));
        return 2;
    }

    struct client_state client = {0};
    struct wl_registry *registry = wl_display_get_registry(display);
    wl_registry_add_listener(registry, &registry_listener, &client);
    if (roundtrip(display, &client) < 0 || !client.compositor ||
            !client.wm_base || !client.layer_shell) {
        fprintf(stderr, "required Wayland globals unavailable\n");
        return 2;
    }
    xdg_wm_base_add_listener(client.wm_base, &wm_base_listener, &client);

    int result = 1;
    if (test_uncommitted_null_parent(display, &client) == 0 &&
            test_xdg_popup(display, &client) == 0 &&
            test_nested_popup(display, &client) == 0 &&
            test_layer_popup(display, &client) == 0) {
        result = 0;
    }

    wl_registry_destroy(registry);
    zwlr_layer_shell_v1_destroy(client.layer_shell);
    xdg_wm_base_destroy(client.wm_base);
    wl_compositor_destroy(client.compositor);
    wl_display_disconnect(display);

    if (result == 0) {
        printf("popup lifecycle: %d cycles each for null-parent, XDG, nested, and layer-shell parents passed\n",
            POPUP_CYCLES);
    }
    return result;
}
