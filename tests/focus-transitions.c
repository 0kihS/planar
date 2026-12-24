#include <wayland-client.h>
#include <xcb/xcb.h>
#include <xcb/xtest.h>
#include "xdg-shell-client.h"
#include "wlr-layer-shell-unstable-v1-client.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

struct window {
    const char *name;
    const char *app_id;
    char window_id[128];
    struct wl_surface *surface;
    struct xdg_surface *xdg_surface;
    struct xdg_toplevel *toplevel;
    struct wl_buffer *buffer;
    struct wl_shm_pool *pool;
    void *pixels;
    size_t size;
    int fd;
    bool configured;
    bool activated;
    bool keyboard_focused;
    unsigned keys;
};

struct layer {
    struct wl_surface *surface;
    struct zwlr_layer_surface_v1 *layer_surface;
    struct wl_buffer *buffer;
    struct wl_shm_pool *pool;
    void *pixels;
    size_t size;
    int fd;
    bool configured;
    uint32_t acknowledged_serial;
    uint32_t width;
    uint32_t height;
    unsigned configures;
    bool keyboard_focused;
    unsigned keys;
};

static struct wl_display *display;
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct wl_seat *seat;
static struct wl_keyboard *keyboard;
static struct wl_output *output;
static struct xdg_wm_base *wm_base;
static struct zwlr_layer_shell_v1 *layer_shell;
static struct window *windows[2];
static struct layer *layer;
static struct layer *second_layer;
static void *keyboard_focus;
static xcb_connection_t *xcb;
static int failures;

static void fail(const char *format, ...) {
    va_list args;
    va_start(args, format);
    fprintf(stderr, "FAIL: ");
    vfprintf(stderr, format, args);
    fprintf(stderr, "\n");
    va_end(args);
    failures++;
}

static void roundtrips(int count) {
    for (int i = 0; i < count; i++) {
        if (wl_display_roundtrip(display) < 0) {
            const struct wl_interface *interface = NULL;
            uint32_t id = 0;
            uint32_t code = wl_display_get_protocol_error(display, &interface, &id);
            fail("Wayland roundtrip failed: %s (protocol %u on %s@%u)",
                strerror(errno), code, interface ? interface->name : "?", id);
            return;
        }
    }
}

static void dispatch_pending(void) {
    if (wl_display_prepare_read(display) < 0) {
        wl_display_dispatch_pending(display);
        return;
    }
    if (wl_display_flush(display) < 0 && errno != EAGAIN) {
        wl_display_cancel_read(display);
        fail("Wayland flush failed: %s", strerror(errno));
        return;
    }
    if (wl_display_read_events(display) < 0) {
        fail("Wayland read failed: %s", strerror(errno));
        return;
    }
    if (wl_display_dispatch_pending(display) < 0) {
        fail("Wayland dispatch failed: %s", strerror(errno));
    }
}

static const struct wl_seat_listener seat_listener;

static void registry_global(void *data, struct wl_registry *registry,
        uint32_t name, const char *interface, uint32_t version) {
    (void)data;
    if (strcmp(interface, wl_compositor_interface.name) == 0) {
        compositor = wl_registry_bind(registry, name, &wl_compositor_interface, 5);
    } else if (strcmp(interface, wl_shm_interface.name) == 0) {
        shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
    } else if (strcmp(interface, wl_seat_interface.name) == 0) {
        seat = wl_registry_bind(registry, name, &wl_seat_interface, 7);
        wl_seat_add_listener(seat, &seat_listener, NULL);
    } else if (strcmp(interface, wl_output_interface.name) == 0 && !output) {
        output = wl_registry_bind(registry, name, &wl_output_interface, 4);
    } else if (strcmp(interface, xdg_wm_base_interface.name) == 0) {
        wm_base = wl_registry_bind(registry, name, &xdg_wm_base_interface, 3);
    } else if (strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0) {
        layer_shell = wl_registry_bind(registry, name, &zwlr_layer_shell_v1_interface, 4);
    }
    (void)version;
}

static void registry_remove(void *data, struct wl_registry *registry, uint32_t name) {
    (void)data;
    (void)registry;
    (void)name;
}

static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_remove,
};

static void wm_ping(void *data, struct xdg_wm_base *base, uint32_t serial) {
    (void)data;
    xdg_wm_base_pong(base, serial);
}

static const struct xdg_wm_base_listener wm_listener = {
    .ping = wm_ping,
};

static void surface_configure(void *data, struct xdg_surface *surface, uint32_t serial) {
    struct window *window = data;
    window->configured = true;
    xdg_surface_ack_configure(surface, serial);
}

static const struct xdg_surface_listener xdg_surface_listener = {
    .configure = surface_configure,
};

static void toplevel_configure(void *data, struct xdg_toplevel *toplevel,
        int32_t width, int32_t height, struct wl_array *states) {
    struct window *window = data;
    (void)toplevel;
    (void)width;
    (void)height;
    bool activated = false;
    uint32_t *state;
    wl_array_for_each(state, states) {
        if (*state == XDG_TOPLEVEL_STATE_ACTIVATED) {
            activated = true;
        }
    }
    window->activated = activated;
}

static void toplevel_close(void *data, struct xdg_toplevel *toplevel) {
    (void)data;
    (void)toplevel;
}

static void toplevel_configure_bounds(void *data, struct xdg_toplevel *toplevel,
        int32_t width, int32_t height) {
    (void)data;
    (void)toplevel;
    (void)width;
    (void)height;
}

static const struct xdg_toplevel_listener toplevel_listener = {
    .configure = toplevel_configure,
    .close = toplevel_close,
    .configure_bounds = toplevel_configure_bounds,
};

static void layer_configure(void *data, struct zwlr_layer_surface_v1 *surface,
        uint32_t serial, uint32_t width, uint32_t height) {
    struct layer *layer = data;
    layer->width = width;
    layer->height = height;
    layer->configures++;
    layer->configured = true;
    if (serial != layer->acknowledged_serial) {
        layer->acknowledged_serial = serial;
        zwlr_layer_surface_v1_ack_configure(surface, serial);
    }
}

static void layer_closed(void *data, struct zwlr_layer_surface_v1 *surface) {
    (void)data;
    (void)surface;
}

static const struct zwlr_layer_surface_v1_listener layer_listener = {
    .configure = layer_configure,
    .closed = layer_closed,
};

static void keyboard_keymap(void *data, struct wl_keyboard *wl_keyboard,
        uint32_t format, int32_t fd, uint32_t size) {
    (void)data;
    (void)wl_keyboard;
    (void)format;
    (void)size;
    close(fd);
}

static void set_keyboard_focus(void *surface, bool focused) {
    if (focused) {
        keyboard_focus = surface;
    } else if (keyboard_focus == surface) {
        keyboard_focus = NULL;
    }

    for (size_t i = 0; i < 2; i++) {
        if (windows[i] && windows[i]->surface == surface) {
            windows[i]->keyboard_focused = focused;
        }
    }
    if (layer && layer->surface == surface) {
        layer->keyboard_focused = focused;
    }
    if (second_layer && second_layer->surface == surface) {
        second_layer->keyboard_focused = focused;
    }
}

static void keyboard_enter(void *data, struct wl_keyboard *wl_keyboard,
        uint32_t serial, struct wl_surface *surface, struct wl_array *keys) {
    (void)data;
    (void)wl_keyboard;
    (void)serial;
    (void)keys;
    set_keyboard_focus(surface, true);
}

static void keyboard_leave(void *data, struct wl_keyboard *wl_keyboard,
        uint32_t serial, struct wl_surface *surface) {
    (void)data;
    (void)wl_keyboard;
    (void)serial;
    set_keyboard_focus(surface, false);
}

static void keyboard_key(void *data, struct wl_keyboard *wl_keyboard,
        uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
    (void)data;
    (void)wl_keyboard;
    (void)serial;
    (void)time;
    (void)key;
    if (state != WL_KEYBOARD_KEY_STATE_PRESSED || !keyboard_focus) {
        return;
    }
    for (size_t i = 0; i < 2; i++) {
        if (windows[i] && windows[i]->surface == keyboard_focus) {
            windows[i]->keys++;
        }
    }
    if (layer && layer->surface == keyboard_focus) {
        layer->keys++;
    }
    if (second_layer && second_layer->surface == keyboard_focus) {
        second_layer->keys++;
    }
}

static void keyboard_modifiers(void *data, struct wl_keyboard *wl_keyboard,
        uint32_t serial, uint32_t depressed, uint32_t latched,
        uint32_t locked, uint32_t group) {
    (void)data;
    (void)wl_keyboard;
    (void)serial;
    (void)depressed;
    (void)latched;
    (void)locked;
    (void)group;
}

static void keyboard_repeat_info(void *data, struct wl_keyboard *wl_keyboard,
        int32_t rate, int32_t delay) {
    (void)data;
    (void)wl_keyboard;
    (void)rate;
    (void)delay;
}

static const struct wl_keyboard_listener keyboard_listener = {
    .keymap = keyboard_keymap,
    .enter = keyboard_enter,
    .leave = keyboard_leave,
    .key = keyboard_key,
    .modifiers = keyboard_modifiers,
    .repeat_info = keyboard_repeat_info,
};

static void seat_capabilities(void *data, struct wl_seat *wl_seat, uint32_t capabilities) {
    (void)data;
    if ((capabilities & WL_SEAT_CAPABILITY_KEYBOARD) && !keyboard) {
        keyboard = wl_seat_get_keyboard(wl_seat);
        wl_keyboard_add_listener(keyboard, &keyboard_listener, NULL);
    }
}

static void seat_name(void *data, struct wl_seat *wl_seat, const char *name) {
    (void)data;
    (void)wl_seat;
    (void)name;
}

static const struct wl_seat_listener seat_listener = {
    .capabilities = seat_capabilities,
    .name = seat_name,
};

static void buffer_release(void *data, struct wl_buffer *buffer) {
    (void)data;
    (void)buffer;
}

static const struct wl_buffer_listener buffer_listener = {
    .release = buffer_release,
};

static int create_buffer(struct wl_surface *surface, struct wl_buffer **buffer,
        struct wl_shm_pool **pool, void **pixels, size_t *size, int *fd,
        int width, int height) {
    *size = (size_t)width * (size_t)height * 4;
    char path[] = "/tmp/planar-focus-shm-XXXXXX";
    *fd = mkstemp(path);
    if (*fd < 0) {
        unlink(path);
        return -1;
    }
    unlink(path);
    if (ftruncate(*fd, (off_t)*size) < 0) {
        close(*fd);
        return -1;
    }
    *pixels = mmap(NULL, *size, PROT_READ | PROT_WRITE, MAP_SHARED, *fd, 0);
    if (*pixels == MAP_FAILED) {
        close(*fd);
        return -1;
    }
    memset(*pixels, 0x40, *size);
    *pool = wl_shm_create_pool(shm, *fd, (int)*size);
    *buffer = wl_shm_pool_create_buffer(*pool, 0, width, height,
        width * 4, WL_SHM_FORMAT_XRGB8888);
    wl_buffer_add_listener(*buffer, &buffer_listener, NULL);
    wl_surface_attach(surface, *buffer, 0, 0);
    wl_surface_damage_buffer(surface, 0, 0, width, height);
    return 0;
}

static void destroy_buffer(struct wl_buffer *buffer, struct wl_shm_pool *pool,
        void *pixels, size_t size, int fd) {
    if (buffer) {
        wl_buffer_destroy(buffer);
    }
    if (pool) {
        wl_shm_pool_destroy(pool);
    }
    if (pixels && pixels != MAP_FAILED) {
        munmap(pixels, size);
    }
    if (fd >= 0) {
        close(fd);
    }
}

static int window_init(struct window *window, const char *name, const char *app_id) {
    memset(window, 0, sizeof(*window));
    window->name = name;
    window->app_id = app_id;
    window->fd = -1;
    window->window_id[0] = '\0';
    window->surface = wl_compositor_create_surface(compositor);
    window->xdg_surface = xdg_wm_base_get_xdg_surface(wm_base, window->surface);
    xdg_surface_add_listener(window->xdg_surface, &xdg_surface_listener, window);
    window->toplevel = xdg_surface_get_toplevel(window->xdg_surface);
    xdg_toplevel_add_listener(window->toplevel, &toplevel_listener, window);
    xdg_toplevel_set_title(window->toplevel, name);
    xdg_toplevel_set_app_id(window->toplevel, app_id);
    wl_surface_commit(window->surface);

    for (int i = 0; i < 100 && !window->configured; i++) {
        roundtrips(1);
    }
    if (!window->configured) {
        fail("%s did not receive its initial configure", name);
        return -1;
    }
    if (create_buffer(window->surface, &window->buffer, &window->pool,
            &window->pixels, &window->size, &window->fd, 320, 200) < 0) {
        fail("could not create %s buffer", name);
        return -1;
    }
    wl_surface_commit(window->surface);
    roundtrips(3);
    return 0;
}

static void window_unmap(struct window *window) {
    window->activated = false;
    wl_surface_attach(window->surface, NULL, 0, 0);
    wl_surface_commit(window->surface);
    roundtrips(3);
}

static void window_destroy(struct window *window) {
    if (window->toplevel) {
        xdg_toplevel_destroy(window->toplevel);
    }
    if (window->xdg_surface) {
        xdg_surface_destroy(window->xdg_surface);
    }
    if (window->surface) {
        wl_surface_destroy(window->surface);
    }
    destroy_buffer(window->buffer, window->pool, window->pixels, window->size, window->fd);
}

static int layer_init(struct layer *layer) {
    memset(layer, 0, sizeof(*layer));
    layer->fd = -1;
    layer->surface = wl_compositor_create_surface(compositor);
    layer->layer_surface = zwlr_layer_shell_v1_get_layer_surface(layer_shell,
        layer->surface, output, ZWLR_LAYER_SHELL_V1_LAYER_TOP, "focus-test");
    zwlr_layer_surface_v1_add_listener(layer->layer_surface, &layer_listener, layer);
    zwlr_layer_surface_v1_set_size(layer->layer_surface, 240, 40);
    zwlr_layer_surface_v1_set_anchor(layer->layer_surface,
        ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT);
    zwlr_layer_surface_v1_set_keyboard_interactivity(layer->layer_surface,
        ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND);
    wl_surface_commit(layer->surface);
    for (int i = 0; i < 100 && !layer->configured; i++) {
        roundtrips(1);
    }
    if (!layer->configured) {
        fail("layer surface did not receive its initial configure");
        return -1;
    }
    if (layer->width == 0 || layer->height == 0) {
        fail("layer configure had invalid dimensions %ux%u", layer->width, layer->height);
        return -1;
    }
    if (create_buffer(layer->surface, &layer->buffer, &layer->pool,
            &layer->pixels, &layer->size, &layer->fd,
            (int)layer->width, (int)layer->height) < 0) {
        fail("could not create layer buffer");
        return -1;
    }
    wl_surface_commit(layer->surface);
    roundtrips(3);
    return 0;
}

static void layer_unmap(struct layer *layer) {
    wl_surface_attach(layer->surface, NULL, 0, 0);
    wl_surface_commit(layer->surface);
    roundtrips(3);
}

static void layer_destroy(struct layer *layer) {
    if (layer->layer_surface) {
        zwlr_layer_surface_v1_destroy(layer->layer_surface);
    }
    if (layer->surface) {
        wl_surface_destroy(layer->surface);
    }
    destroy_buffer(layer->buffer, layer->pool, layer->pixels, layer->size, layer->fd);
}

static int ipc_command(const char *command, char *response, size_t capacity) {
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    const char *name = getenv("WAYLAND_DISPLAY");
    if (!runtime || !name) {
        return -1;
    }
    char path[sizeof(((struct sockaddr_un *)0)->sun_path)];
    int length = snprintf(path, sizeof(path), "%s/planar.%s.sock", runtime, name);
    if (length < 0 || (size_t)length >= sizeof(path)) {
        return -1;
    }

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        return -1;
    }
    struct sockaddr_un address = {0};
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path, path, strlen(path) + 1);
    if (connect(fd, (struct sockaddr *)&address, sizeof(address)) < 0) {
        close(fd);
        return -1;
    }

    char line[512];
    length = snprintf(line, sizeof(line), "%s\n", command);
    size_t written = 0;
    while (written < (size_t)length) {
        ssize_t result = write(fd, line + written, (size_t)length - written);
        if (result <= 0) {
            close(fd);
            return -1;
        }
        written += (size_t)result;
    }

    size_t used = 0;
    while (used + 1 < capacity) {
        ssize_t result = read(fd, response + used, capacity - used - 1);
        if (result <= 0) {
            break;
        }
        used += (size_t)result;
        if (memchr(response, '\n', used)) {
            break;
        }
    }
    close(fd);
    response[used] = '\0';
    return 0;
}

static void lookup_window_ids(void) {
    char response[8192];
    if (ipc_command("get windows", response, sizeof(response)) < 0) {
        fail("get windows failed");
        return;
    }
    for (size_t i = 0; i < 2; i++) {
        char key[160];
        snprintf(key, sizeof(key), "{\"id\":\"");
        char *object = response;
        while ((object = strstr(object, key)) != NULL) {
            char *id = object + strlen(key);
            char *end = strchr(id, '"');
            char *app = end ? strstr(end, "\"app_id\":\"") : NULL;
            if (!end || !app) {
                break;
            }
            app += strlen("\"app_id\":\"");
            char *end_app = strchr(app, '"');
            size_t app_length = end_app ? (size_t)(end_app - app) : 0;
            if (app_length == strlen(windows[i]->app_id) &&
                    memcmp(app, windows[i]->app_id, app_length) == 0) {
                if ((size_t)(end - id) >= sizeof(windows[i]->window_id)) {
                    fail("invalid ID for %s", windows[i]->app_id);
                    break;
                }
                memcpy(windows[i]->window_id, id, (size_t)(end - id));
                windows[i]->window_id[end - id] = '\0';
                break;
            }
            object = end + 1;
        }
    }
    for (size_t i = 0; i < 2; i++) {
        if (windows[i]->window_id[0] == '\0') {
            fail("get windows did not include %s: %s", windows[i]->app_id, response);
        }
    }
}

static void command(const char *command) {
    char response[4096];
    if (ipc_command(command, response, sizeof(response)) < 0) {
        fail("IPC command failed: %s", command);
        return;
    }
    if (!strstr(response, "\"ok\":true")) {
        fail("IPC command %s returned %s", command, response);
    }
}

static void check_window_focus(struct window *window, bool focused, const char *where) {
    if (keyboard && window->keyboard_focused != focused) {
        fail("%s: %s keyboard focus=%d, expected %d", where, window->name,
            window->keyboard_focused, focused);
    }
    if (window->activated != focused) {
        fail("%s: %s activated=%d, expected %d", where, window->name,
            window->activated, focused);
    }
}

static void expect_focus(void *expected, const char *where) {
    roundtrips(3);
    for (size_t i = 0; i < 2; i++) {
        check_window_focus(windows[i], windows[i] == expected, where);
    }
    if (layer && keyboard && layer->keyboard_focused != (layer == expected)) {
        fail("%s: layer keyboard focus=%d, expected %d", where,
            layer->keyboard_focused, layer == expected);
    }
    if (second_layer && keyboard &&
            second_layer->keyboard_focused != (second_layer == expected)) {
        fail("%s: second layer keyboard focus=%d, expected %d", where,
            second_layer->keyboard_focused, second_layer == expected);
    }
    if (expected != layer && expected != second_layer) {
        char response[4096];
        if (ipc_command("get focused", response, sizeof(response)) < 0) {
            fail("%s: get focused failed", where);
        } else if (expected) {
            struct window *window = expected;
            if (!strstr(response, window->window_id)) {
                fail("%s: server focus response %s does not name %s",
                    where, response, window->window_id);
            }
        } else if (!strstr(response, "\"ok\":false") &&
                strstr(response, "planar-focus-")) {
            fail("%s: server retained hidden focus: %s", where, response);
        }
    }
}

static void expect_key(void *expected, const char *where) {
    if (!keyboard || !xcb) {
        return;
    }
    unsigned before[2] = {windows[0]->keys, windows[1]->keys};
    unsigned layer_before = layer ? layer->keys : 0;
    unsigned second_layer_before = second_layer ? second_layer->keys : 0;
    xcb_test_fake_input(xcb, XCB_KEY_PRESS, 38, XCB_CURRENT_TIME, XCB_NONE, 0, 0, 0);
    xcb_test_fake_input(xcb, XCB_KEY_RELEASE, 38, XCB_CURRENT_TIME, XCB_NONE, 0, 0, 0);
    xcb_flush(xcb);
    struct timespec delay = {.tv_nsec = 50000000};
    nanosleep(&delay, NULL);
    roundtrips(2);

    for (size_t i = 0; i < 2; i++) {
        unsigned expected_count = before[i] + (windows[i] == expected ? 1 : 0);
        if (windows[i]->keys != expected_count) {
            fail("%s: %s key count=%u, expected %u", where, windows[i]->name,
                windows[i]->keys, expected_count);
        }
    }
    if (layer) {
        unsigned expected_count = layer_before + (layer == expected ? 1 : 0);
        if (layer->keys != expected_count) {
            fail("%s: layer key count=%u, expected %u", where,
                layer->keys, expected_count);
        }
    }
    if (second_layer) {
        unsigned expected_count = second_layer_before + (second_layer == expected ? 1 : 0);
        if (second_layer->keys != expected_count) {
            fail("%s: second layer key count=%u, expected %u", where,
                second_layer->keys, expected_count);
        }
    }
}

static void test_switch(void) {
    command("workspace 2");
    expect_focus(NULL, "switch to empty workspace");
    expect_key(NULL, "switch to empty workspace");
    command("workspace 1");
    expect_focus(windows[1], "switch back to occupied workspace");
    expect_key(windows[1], "switch back to occupied workspace");

    char focus_command[160];
    snprintf(focus_command, sizeof(focus_command), "focus_window %s", windows[0]->window_id);
    command(focus_command);
    expect_focus(windows[0], "explicit focus before second switch");
    command("workspace 2");
    expect_focus(NULL, "second switch to empty workspace");
    command("workspace 1");
    expect_focus(windows[0], "most recently focused fallback");
}

static void test_move_active(void) {
    command("move_to_workspace 2");
    expect_focus(windows[0], "active move leaves visible fallback");
    expect_key(windows[0], "active move leaves visible fallback");
    command("move_to_workspace 2");
    expect_focus(NULL, "active move leaves no visible window");
    expect_key(NULL, "active move leaves no visible window");
    command("workspace 2");
    expect_focus(windows[0], "switch to workspace containing moved windows");
}

static void test_move_direct(void) {
    char move_command[320];
    snprintf(move_command, sizeof(move_command), "move_window_to_workspace %s 2", windows[1]->window_id);
    command(move_command);
    expect_focus(windows[0], "direct move leaves visible fallback");
    expect_key(windows[0], "direct move leaves visible fallback");
    snprintf(move_command, sizeof(move_command), "move_window_to_workspace %s 2", windows[0]->window_id);
    command(move_command);
    expect_focus(NULL, "direct move leaves no visible window");
    expect_key(NULL, "direct move leaves no visible window");
    command("workspace 2");
    expect_focus(windows[0], "switch after direct moves");
}

static void test_unmap(void) {
    window_unmap(windows[1]);
    expect_focus(windows[0], "focused unmap leaves visible fallback");
    expect_key(windows[0], "focused unmap leaves visible fallback");
    window_unmap(windows[0]);
    expect_focus(NULL, "last focused unmap clears focus");
    expect_key(NULL, "last focused unmap clears focus");
}

static void test_layer(void) {
    if (!layer_shell || !output) {
        fail("layer-shell or output global unavailable");
        return;
    }
    layer = calloc(1, sizeof(*layer));
    if (!layer || layer_init(layer) < 0) {
        return;
    }
    expect_focus(layer, "keyboard-interactive layer map");
    expect_key(layer, "keyboard-interactive layer map");
    second_layer = calloc(1, sizeof(*second_layer));
    if (!second_layer || layer_init(second_layer) < 0) {
        return;
    }
    expect_focus(second_layer, "second keyboard-interactive layer map");
    expect_key(second_layer, "second keyboard-interactive layer map");
    unsigned configures_before_unmap = second_layer->configures;
    layer_unmap(layer);
    roundtrips(2);
    if (second_layer->configures <= configures_before_unmap) {
        fail("remaining layer was not rearranged after panel unmap");
    }
    expect_focus(second_layer, "unfocused layer unmap preserves visible layer focus");
    expect_key(second_layer, "unfocused layer unmap preserves visible layer focus");
    layer_unmap(second_layer);
    expect_focus(windows[1], "last layer unmap restores toplevel fallback");
    expect_key(windows[1], "last layer unmap restores toplevel fallback");
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s switch|move-active|move-direct|unmap|layer\n", argv[0]);
        return 2;
    }
    const char *mode = argv[1];
    bool keyboard_required = getenv("PLANAR_FOCUS_REQUIRE_KEYBOARD") &&
        strcmp(getenv("PLANAR_FOCUS_REQUIRE_KEYBOARD"), "1") == 0;

    display = wl_display_connect(NULL);
    if (!display) {
        fail("could not connect to Wayland display");
        return 1;
    }
    struct wl_registry *registry = wl_display_get_registry(display);
    wl_registry_add_listener(registry, &registry_listener, NULL);
    roundtrips(2);
    if (!compositor || !shm || !wm_base || !seat) {
        fail("required Wayland globals are unavailable");
        return 1;
    }
    xdg_wm_base_add_listener(wm_base, &wm_listener, NULL);
    roundtrips(1);
    for (int i = 0; i < 100 && keyboard_required && !keyboard; i++) {
        struct timespec delay = {.tv_nsec = 20000000};
        nanosleep(&delay, NULL);
        dispatch_pending();
    }
    if (keyboard_required && !keyboard) {
        fail("seat did not provide a keyboard");
        return 1;
    }

    struct window one;
    struct window two;
    windows[0] = &one;
    windows[1] = &two;
    if (window_init(&one, "focus-one", "planar-focus-one") < 0 ||
            window_init(&two, "focus-two", "planar-focus-two") < 0) {
        return 1;
    }
    lookup_window_ids();
    expect_focus(&two, "initial map");

    if (keyboard && getenv("DISPLAY")) {
        xcb = xcb_connect(NULL, NULL);
        if (xcb_connection_has_error(xcb)) {
            fail("could not connect to isolated X11 display");
            xcb_disconnect(xcb);
            xcb = NULL;
        }
    }
    expect_key(&two, "initial map");

    if (strcmp(mode, "switch") == 0) {
        test_switch();
    } else if (strcmp(mode, "move-active") == 0) {
        test_move_active();
    } else if (strcmp(mode, "move-direct") == 0) {
        test_move_direct();
    } else if (strcmp(mode, "unmap") == 0) {
        test_unmap();
    } else if (strcmp(mode, "layer") == 0) {
        test_layer();
    } else {
        fail("unknown mode %s", mode);
    }

    if (second_layer) {
        layer_destroy(second_layer);
        free(second_layer);
    }
    if (layer) {
        layer_destroy(layer);
        free(layer);
    }
    roundtrips(2);
    window_destroy(&two);
    window_destroy(&one);
    if (xcb) {
        xcb_disconnect(xcb);
    }
    if (keyboard) {
        wl_keyboard_destroy(keyboard);
    }
    if (seat) {
        wl_seat_destroy(seat);
    }
    if (output) {
        wl_output_destroy(output);
    }
    if (layer_shell) {
        zwlr_layer_shell_v1_destroy(layer_shell);
    }
    wl_registry_destroy(registry);
    xdg_wm_base_destroy(wm_base);
    wl_display_disconnect(display);

    if (failures) {
        fprintf(stderr, "%s: %d focus checks failed\n", mode, failures);
        return 1;
    }
    printf("PASS: %s\n", mode);
    return 0;
}
