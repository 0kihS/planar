#include "group.h"
#include "server.h"
#include "toplevel.h"
#include "decoration.h"
#include "workspaces.h"
#include "ipc.h"
#include "cursor.h"
#include <math.h>

#include <json-c/json.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static uint32_t next_group_id = 0;

static const float group_palette[][4] = {
    {0.9f, 0.4f, 0.4f, 1.0f},  // Red
    {0.5f, 0.8f, 0.4f, 1.0f},  // Green
    {0.6f, 0.4f, 0.9f, 1.0f},  // Purple
    {0.9f, 0.7f, 0.3f, 1.0f},  // Orange
    {0.9f, 0.5f, 0.7f, 1.0f},  // Pink
    {0.4f, 0.6f, 0.9f, 1.0f},  // Blue
    {0.8f, 0.8f, 0.4f, 1.0f},  // Yellow
    {0.6f, 0.9f, 0.7f, 1.0f},  // Mint
};
static const int group_palette_size = sizeof(group_palette) / sizeof(group_palette[0]);
static uint32_t next_color_index = 0;

static json_object *group_id_event(const char *group_id) {
    json_object *event = json_object_new_object();
    if (!event) {
        return NULL;
    }

    json_object_object_add(event, "id",
        json_object_new_string(group_id ? group_id : ""));
    return event;
}

static json_object *group_window_event(const char *group_id, const char *window_id) {
    json_object *event = json_object_new_object();
    if (!event) {
        return NULL;
    }

    json_object_object_add(event, "group",
        json_object_new_string(group_id ? group_id : ""));
    json_object_object_add(event, "window",
        json_object_new_string(window_id ? window_id : ""));
    return event;
}

struct planar_group *group_create(struct planar_server *server, const char *group_id) {
    if (group_id && find_group_by_id(server, group_id)) return NULL;

    struct planar_group *group = calloc(1, sizeof(*group));
    if (!group) {
        return NULL;
    }

    group->server = server;

    if (group_id) {
        group->group_id = strdup(group_id);
    } else {
        char buf[32];
        do {
            snprintf(buf, sizeof(buf), "group:%u", next_group_id++);
        } while (find_group_by_id(server, buf));
        group->group_id = strdup(buf);
    }

    if (!group->group_id) {
        free(group);
        return NULL;
    }

    wl_list_init(&group->members);

    const float *color = group_palette[next_color_index % group_palette_size];
    group->border_color[0] = color[0];
    group->border_color[1] = color[1];
    group->border_color[2] = color[2];
    group->border_color[3] = color[3];
    next_color_index++;

    wl_list_insert(&server->groups, &group->link);

    // Broadcast group_create event
    ipc_broadcast_json_event(server, "group_create",
        group_id_event(group->group_id));

    return group;
}

void group_destroy(struct planar_group *group) {
    if (!group) return;

    // Broadcast group_delete event before destroying
    if (group->server) {
        ipc_broadcast_json_event(group->server, "group_delete",
            group_id_event(group->group_id));
    }

    // Remove all members first
    struct planar_group_member *member, *tmp;
    wl_list_for_each_safe(member, tmp, &group->members, link) {
        if (member->toplevel) {
            member->toplevel->group = NULL;
            // Reset decoration color
            if (member->toplevel->decoration) {
                decoration_update_geometry(member->toplevel->decoration);
            }
        }
        wl_list_remove(&member->link);
        free(member);
    }

    wl_list_remove(&group->link);
    free(group->group_id);
    free(group);
}

static struct planar_toplevel *group_get_anchor(struct planar_group *group) {
    if (!group || wl_list_empty(&group->members)) return NULL;

    struct planar_group_member *first = wl_container_of(group->members.next, first, link);
    return first->toplevel;
}

bool group_add_toplevel(struct planar_group *group, struct planar_toplevel *toplevel) {
    if (!group || !toplevel) return false;
    if (toplevel->group == group) return true;

    struct planar_toplevel *anchor = group_get_anchor(group);
    if (anchor && anchor->workspace != toplevel->workspace) return false;

    struct planar_group_member *member = calloc(1, sizeof(*member));
    if (!member) return false;

    group_remove_toplevel_from_any(group->server, toplevel);
    member->toplevel = toplevel;
    wl_list_insert(group->members.prev, &member->link);  // append to end
    toplevel->group = group;

    // Update decoration to show group color
    group_update_decorations(group);

    // Broadcast group_add event
    if (group->server && toplevel->window_id) {
        ipc_broadcast_json_event(group->server, "group_add",
            group_window_event(group->group_id, toplevel->window_id));
    }

    return true;
}

bool group_remove_toplevel(struct planar_group *group, struct planar_toplevel *toplevel) {
    if (!group || !toplevel) return false;

    struct planar_group_member *member = group_find_member(group, toplevel);
    if (!member) return false;

    // Broadcast group_remove event before removing
    if (group->server && toplevel->window_id) {
        ipc_broadcast_json_event(group->server, "group_remove",
            group_window_event(group->group_id, toplevel->window_id));
    }

    wl_list_remove(&member->link);
    toplevel->group = NULL;
    free(member);

    // Reset decoration color for removed window
    if (toplevel->decoration) {
        decoration_update_geometry(toplevel->decoration);
    }

    return true;
}

void group_remove_toplevel_from_any(struct planar_server *server, struct planar_toplevel *toplevel) {
    (void)server;  // May be used for future cleanup operations
    if (!toplevel || !toplevel->group) return;

    struct planar_group *group = toplevel->group;
    group_remove_toplevel(group, toplevel);

    // Destroy empty groups
    if (group_is_empty(group)) {
        group_destroy(group);
    }
}

struct planar_group *find_group_by_id(struct planar_server *server, const char *group_id) {
    if (!server || !group_id) return NULL;

    struct planar_group *group;
    wl_list_for_each(group, &server->groups, link) {
        if (strcmp(group->group_id, group_id) == 0) {
            return group;
        }
    }
    return NULL;
}

struct planar_group_member *group_find_member(struct planar_group *group, struct planar_toplevel *toplevel) {
    if (!group || !toplevel) return NULL;

    struct planar_group_member *member;
    wl_list_for_each(member, &group->members, link) {
        if (member->toplevel == toplevel) {
            return member;
        }
    }
    return NULL;
}

bool group_is_empty(struct planar_group *group) {
    return !group || wl_list_empty(&group->members);
}

int group_member_count(struct planar_group *group) {
    if (!group) return 0;

    int count = 0;
    struct planar_group_member *member;
    wl_list_for_each(member, &group->members, link) {
        count++;
    }
    return count;
}

void group_move_by(struct planar_group *group, double delta_x, double delta_y) {
    if (!group) return;

    struct planar_group_member *member;
    wl_list_for_each(member, &group->members, link) {
        struct planar_toplevel *toplevel = member->toplevel;
        if (!toplevel) continue;

        move_toplevel(toplevel,
            toplevel->logical_x + delta_x,
            toplevel->logical_y + delta_y);
    }
}

void group_move_to(struct planar_group *group, double x, double y) {
    if (!group) return;

    struct planar_toplevel *anchor = group_get_anchor(group);
    if (!anchor) return;

    double delta_x = x - anchor->logical_x;
    double delta_y = y - anchor->logical_y;

    group_move_by(group, delta_x, delta_y);
}

void group_update_decorations(struct planar_group *group) {
    if (!group) return;

    struct planar_group_member *member;
    wl_list_for_each(member, &group->members, link) {
        if (member->toplevel && member->toplevel->decoration) {
            decoration_update_geometry(member->toplevel->decoration);
        }
    }
}

bool group_get_bounds(struct planar_group *group, struct wlr_box *bounds) {
    *bounds = (struct wlr_box){0};
    struct planar_group_member *member;
    wl_list_for_each(member, &group->members, link) {
        toplevel_expand_bounds(member->toplevel, bounds);
    }
    return !wlr_box_empty(bounds);
}

bool group_tile(struct planar_group *group, struct planar_toplevel *origin) {
    double x = 0, y = 0;
    bool started = false;
    struct planar_group_member *member;
    wl_list_for_each(member, &group->members, link) {
        struct planar_toplevel *window = member->toplevel;
        struct wlr_box box = {0};
        toplevel_expand_bounds(window, &box);
        if (wlr_box_empty(&box)) continue;

        if (!started) {
            if (!origin) origin = window;
            x = origin->logical_x;
            y = origin->logical_y;
            started = true;
        }
        move_toplevel(window, x, y);
        x += box.width + 10;
    }
    return started;
}

static struct planar_toplevel *group_focus_target(struct planar_group *group) {
    // Workspace order is most recently focused first.
    struct planar_toplevel *anchor = group_get_anchor(group);
    if (!anchor) return NULL;

    struct planar_toplevel *window;
    wl_list_for_each(window, &anchor->workspace->toplevels, link) {
        if (window->group == group && window->mapped) return window;
    }
    return NULL;
}

static struct wlr_box group_viewport(struct planar_server *server) {
    struct wlr_output *output = wlr_output_layout_output_at(
        server->output_layout, server->cursor->x, server->cursor->y);
    if (!output) return (struct wlr_box){0};

    struct wlr_box viewport;
    wlr_output_layout_get_box(server->output_layout, output, &viewport);
    struct planar_output *view;
    wl_list_for_each(view, &server->outputs, link) {
        if (view->wlr_output != output) continue;
        if (!wlr_box_empty(&view->usable_area)) {
            viewport.x += view->usable_area.x;
            viewport.y += view->usable_area.y;
            viewport.width = view->usable_area.width;
            viewport.height = view->usable_area.height;
        }
        break;
    }
    return viewport;
}

bool group_fit(struct planar_group *group) {
    struct planar_toplevel *target = group_focus_target(group);
    if (!target) return false;

    struct planar_server *server = group->server;
    if (wlr_seat_keyboard_has_grab(server->seat)) return false;

    struct wlr_box bounds;
    if (!group_get_bounds(group, &bounds)) return false;

    struct wlr_box viewport = group_viewport(server);
    if (wlr_box_empty(&viewport)) return false;

    struct planar_workspace *ws = target->workspace;
    if (ws != server->active_workspace && !switch_to_workspace(server, ws->index)) {
        return false;
    }

    // Leave a margin around the group and respect the workspace zoom limits.
    double scale = 0.9 * fmin((double)viewport.width / bounds.width,
                              (double)viewport.height / bounds.height);
    double cx = viewport.x + viewport.width / 2.0;
    double cy = viewport.y + viewport.height / 2.0;
    update_workspace_scale(server, scale, cx, cy);
    set_workspace_offset(server,
        lround(cx - (bounds.x + bounds.width / 2.0) * ws->scale),
        lround(cy - (bounds.y + bounds.height / 2.0) * ws->scale));
    focus_toplevel(target, toplevel_get_surface(target));
    if (server->cursor_mode == PLANAR_CURSOR_PASSTHROUGH) {
        process_cursor_motion(server, server->cursor->x, server->cursor->y, 0);
    }
    return true;
}

bool group_focus_direction(struct planar_server *server, int dx, int dy) {
    struct planar_workspace *ws = server->active_workspace;
    struct planar_toplevel *focused = find_toplevel_by_surface(server,
        server->seat->keyboard_state.focused_surface);
    struct wlr_box origin = {0};
    double x, y;
    if (focused && focused->workspace == ws) {
        if (focused->group) {
            group_get_bounds(focused->group, &origin);
        } else {
            toplevel_expand_bounds(focused, &origin);
        }
        if (wlr_box_empty(&origin)) return false;
        x = origin.x + origin.width / 2.0;
        y = origin.y + origin.height / 2.0;
    } else {
        origin = group_viewport(server);
        if (wlr_box_empty(&origin)) return false;
        x = (origin.x + origin.width / 2.0 - ws->global_offset.x) / ws->scale;
        y = (origin.y + origin.height / 2.0 - ws->global_offset.y) / ws->scale;
    }

    struct planar_group *group, *best = NULL;
    double best_score = INFINITY;
    wl_list_for_each(group, &server->groups, link) {
        struct planar_toplevel *anchor = group_get_anchor(group);
        if (!anchor || anchor->workspace != ws) continue;

        struct wlr_box bounds;
        if (!group_get_bounds(group, &bounds)) continue;
        double vx = bounds.x + bounds.width / 2.0 - x;
        double vy = bounds.y + bounds.height / 2.0 - y;
        double forward = vx * dx + vy * dy;
        double sideways = fabs(vx * dy - vy * dx);
        // Stay within 45 degrees of the requested axis and favor alignment.
        if (forward <= 0 || sideways > forward) continue;
        double score = forward + 2 * sideways;
        if (score < best_score || (score == best_score &&
                strcmp(group->group_id, best->group_id) < 0)) {
            best = group;
            best_score = score;
        }
    }

    // Consume the shortcut at the edge without wrapping or moving the view.
    return !best || group_fit(best);
}
