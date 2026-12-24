#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <errno.h>

#define BUFFER_SIZE 4096
#define RESPONSE_MAX (256 * 1024)

static int write_all(int fd, const char *buf, size_t len) {
    while (len > 0) {
        ssize_t written = write(fd, buf, len);
        if (written > 0) {
            buf += written;
            len -= written;
            continue;
        }
        if (written < 0 && errno == EINTR) {
            continue;
        }
        return -1;
    }
    return 0;
}

static ssize_t read_response(int fd, char *buf, size_t capacity) {
    size_t len = 0;
    while (len < capacity - 1) {
        ssize_t count = read(fd, buf + len, capacity - 1 - len);
        if (count > 0) {
            char *newline = memchr(buf + len, '\n', count);
            if (newline) {
                len = newline - buf + 1;
                break;
            }
            len += count;
            continue;
        }
        if (count == 0) {
            break;
        }
        if (errno == EINTR) {
            continue;
        }
        fprintf(stderr, "Failed to read response: %s\n", strerror(errno));
        return -1;
    }
    if (len == capacity - 1 && buf[len - 1] != '\n') {
        fprintf(stderr, "Response exceeds %d bytes\n", RESPONSE_MAX);
        return -1;
    }
    buf[len] = '\0';
    return len;
}

static void print_usage(const char *prog) {
    fprintf(stderr, "Usage: %s [options] <command> [args...]\n", prog);
    fprintf(stderr, "\nOptions:\n");
    fprintf(stderr, "  -e, --events                Subscribe to events (streams continuously)\n");
    fprintf(stderr, "  -h, --help                  Show this help\n");
    fprintf(stderr, "\nCommands:\n");
    fprintf(stderr, "  workspace <N>               Switch to workspace N\n");
    fprintf(stderr, "  killactive                  Close focused window\n");
    fprintf(stderr, "  move_to_workspace <N>       Move focused window to workspace N\n");
    fprintf(stderr, "  move_workspace <X> <Y>      Pan workspace by offset\n");
    fprintf(stderr, "  focus_window <id>           Focus window by ID\n");
    fprintf(stderr, "  goto_window <id>            Go to and center window by ID\n");
    fprintf(stderr, "  close_window <id>           Close window by ID\n");
    fprintf(stderr, "  move_window <id> <X> <Y>    Move window to logical coordinates\n");
    fprintf(stderr, "  resize_window <id> <W> <H>  Resize window\n");
    fprintf(stderr, "  move_window_to_workspace <id> <N>\n");
    fprintf(stderr, "                              Move window to workspace N\n");
    fprintf(stderr, "  zoom <scale>                Set workspace zoom level\n");
    fprintf(stderr, "  spawn <command>             Spawn a process\n");
    fprintf(stderr, "  send_keys <id> <text>       Send keystrokes to window\n");
    fprintf(stderr, "  set <setting> <value>       Set a runtime setting\n");
    fprintf(stderr, "  get <setting>               Get a runtime setting\n");
    fprintf(stderr, "\nGroup Commands:\n");
    fprintf(stderr, "  group create [name]         Create a group (auto-generates ID if no name)\n");
    fprintf(stderr, "  group delete <group_id>     Delete a group\n");
    fprintf(stderr, "  group add <group_id> <window_id>\n");
    fprintf(stderr, "                              Add window to group\n");
    fprintf(stderr, "  group remove <group_id> <window_id>\n");
    fprintf(stderr, "                              Remove window from group\n");
    fprintf(stderr, "  group move <group_id> <X> <Y>\n");
    fprintf(stderr, "                              Move entire group to position\n");
    fprintf(stderr, "  group color <group_id> <R G B A>\n");
    fprintf(stderr, "                              Set group border color\n");
    fprintf(stderr, "  group tile <group_id>       Tile all windows in a group\n");
    fprintf(stderr, "  group create_from_selection Create group from current selection\n");
    fprintf(stderr, "  tile_focused_group          Tile the group of the focused window\n");
    fprintf(stderr, "\nSelection Commands:\n");
    fprintf(stderr, "  select add <window_id>      Add window to selection\n");
    fprintf(stderr, "  select remove <window_id>   Remove window from selection\n");
    fprintf(stderr, "  select toggle <window_id>   Toggle window in selection\n");
    fprintf(stderr, "  select clear                Clear selection\n");
    fprintf(stderr, "  select all                  Select all windows on current workspace\n");
    fprintf(stderr, "\nSettings:\n");
    fprintf(stderr, "  border_width <N>            Border width in pixels (0-32)\n");
    fprintf(stderr, "  border_color <R G B A>      Border color (floats 0.0-1.0)\n");
    fprintf(stderr, "  zoom_min <N>                Minimum zoom level\n");
    fprintf(stderr, "  zoom_max <N>                Maximum zoom level\n");
    fprintf(stderr, "  zoom_step <N>               Zoom step size\n");
    fprintf(stderr, "  cursor_size <N>             Cursor size (8-128)\n");
    fprintf(stderr, "  snap_enabled <0|1>          Enable/disable window snapping\n");
    fprintf(stderr, "  snap_threshold <N>          Snap distance in pixels (0-100)\n");
    fprintf(stderr, "  workspaces                  Get workspace info (get only)\n");
    fprintf(stderr, "  focused                     Get focused window info (get only)\n");
    fprintf(stderr, "  windows                     List all windows (get only)\n");
    fprintf(stderr, "  window <id>                 Get window info (get only)\n");
    fprintf(stderr, "  groups                      List all groups (get only)\n");
    fprintf(stderr, "  group <id>                  Get group info (get only)\n");
    fprintf(stderr, "  selection                   List selected window IDs (get only)\n");
    fprintf(stderr, "\nEvents (with -e flag):\n");
    fprintf(stderr, "  workspace                   Workspace switched\n");
    fprintf(stderr, "  window_open                 Window opened\n");
    fprintf(stderr, "  window_close                Window closed\n");
    fprintf(stderr, "  window_focus                Window focused\n");
    fprintf(stderr, "  group_create                Group created\n");
    fprintf(stderr, "  group_delete                Group deleted\n");
    fprintf(stderr, "  group_add                   Window added to group\n");
    fprintf(stderr, "  group_remove                Window removed from group\n");
}

static int connect_socket(const char *path) {
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        fprintf(stderr, "Failed to create socket: %s\n", strerror(errno));
        return -1;
    }

    struct sockaddr_un addr = {0};
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);

    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        fprintf(stderr, "Failed to connect to %s: %s\n", path, strerror(errno));
        close(fd);
        return -1;
    }

    return fd;
}

static char *get_socket_path(int event_socket) {
    const char *path = getenv(event_socket ? "PLANAR_EVENT_SOCKET" : "PLANAR_SOCKET");
    if (path) {
        return strdup(path);
    }

    /* Try to construct default path */
    const char *runtime_dir = getenv("XDG_RUNTIME_DIR");
    const char *wayland_display = getenv("WAYLAND_DISPLAY");

    if (!runtime_dir || !wayland_display) {
        fprintf(stderr, "Cannot determine socket path. Set PLANAR_SOCKET or ensure XDG_RUNTIME_DIR and WAYLAND_DISPLAY are set.\n");
        return NULL;
    }

    char *socket_path = malloc(256);
    if (event_socket) {
        snprintf(socket_path, 256, "%s/planar.%s.event.sock", runtime_dir, wayland_display);
    } else {
        snprintf(socket_path, 256, "%s/planar.%s.sock", runtime_dir, wayland_display);
    }
    return socket_path;
}

static int run_command(int argc, char **argv) {
    char *socket_path = get_socket_path(0);
    if (!socket_path) {
        return 1;
    }

    int fd = connect_socket(socket_path);
    free(socket_path);
    if (fd < 0) {
        return 1;
    }

    size_t command_len = 0;
    for (int i = 0; i < argc; i++) {
        size_t remaining = BUFFER_SIZE - 1 - command_len;
        size_t needed = strlen(argv[i]) + (i > 0 ? 1 : 0);
        if (needed > remaining) {
            fprintf(stderr, "Command exceeds %d bytes\n", BUFFER_SIZE - 1);
            close(fd);
            return 1;
        }
        command_len += needed;
    }

    char *cmd = malloc(command_len + 2);
    char *response = malloc(RESPONSE_MAX + 1);
    if (!cmd || !response) {
        fprintf(stderr, "Out of memory\n");
        free(cmd);
        free(response);
        close(fd);
        return 1;
    }

    size_t pos = 0;
    for (int i = 0; i < argc; i++) {
        if (i > 0) {
            cmd[pos++] = ' ';
        }
        size_t len = strlen(argv[i]);
        memcpy(cmd + pos, argv[i], len);
        pos += len;
    }
    cmd[pos++] = '\n';
    cmd[pos] = '\0';

    if (write_all(fd, cmd, pos) < 0) {
        fprintf(stderr, "Failed to send command: %s\n", strerror(errno));
        free(cmd);
        free(response);
        close(fd);
        return 1;
    }
    free(cmd);

    ssize_t len = read_response(fd, response, RESPONSE_MAX + 1);
    close(fd);

    if (len < 0) {
        free(response);
        return 1;
    }

    printf("%s", response);
    int result = strstr(response, "\"ok\":true") ? 0 : 1;
    free(response);
    return result;
}

static int subscribe_events(void) {
    char *socket_path = get_socket_path(1);
    if (!socket_path) {
        return 1;
    }

    int fd = connect_socket(socket_path);
    free(socket_path);
    if (fd < 0) {
        return 1;
    }

    printf("Subscribed to events. Press Ctrl+C to exit.\n");
    fflush(stdout);

    char buf[BUFFER_SIZE];
    while (1) {
        ssize_t len = read(fd, buf, sizeof(buf) - 1);
        if (len <= 0) {
            if (len < 0) {
                fprintf(stderr, "Read error: %s\n", strerror(errno));
            }
            break;
        }
        buf[len] = '\0';
        printf("%s", buf);
        fflush(stdout);
    }

    close(fd);
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        print_usage(argv[0]);
        return 1;
    }

    /* Check for options */
    int arg_start = 1;
    int events_mode = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        } else if (strcmp(argv[i], "-e") == 0 || strcmp(argv[i], "--events") == 0) {
            events_mode = 1;
            arg_start = i + 1;
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "Unknown option: %s\n", argv[i]);
            print_usage(argv[0]);
            return 1;
        } else {
            arg_start = i;
            break;
        }
    }

    if (events_mode) {
        return subscribe_events();
    }

    if (arg_start >= argc) {
        fprintf(stderr, "No command specified\n");
        print_usage(argv[0]);
        return 1;
    }

    return run_command(argc - arg_start, argv + arg_start);
}
