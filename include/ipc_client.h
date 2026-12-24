#ifndef PLANAR_IPC_CLIENT_H
#define PLANAR_IPC_CLIENT_H

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <wayland-server-core.h>

#define IPC_COMMAND_MAX 4095
#define IPC_OUTPUT_MAX (256 * 1024)

struct ipc_client;

typedef void (*ipc_command_func_t)(struct ipc_client *client, char *command,
                                   void *data);

struct ipc_client {
    struct wl_list link;
    int fd;
    struct wl_event_source *event_source;
    struct planar_server *server;
    void *callback_data;
    ipc_command_func_t command_handler;
    char input[IPC_COMMAND_MAX + 1];
    size_t input_len;
    char *output;
    size_t output_len;
    size_t output_offset;
    size_t output_capacity;
    bool disconnect;
    bool input_closed;
    bool close_after_flush;
};

static int ipc_client_update_events(struct ipc_client *client, bool readable) {
    uint32_t mask = WL_EVENT_ERROR | WL_EVENT_HANGUP;
    if (readable && !client->input_closed) {
        mask |= WL_EVENT_READABLE;
    }
    if (client->output_offset < client->output_len) {
        mask |= WL_EVENT_WRITABLE;
    }
    return wl_event_source_fd_update(client->event_source, mask);
}

static int ipc_client_handle_event(int fd, uint32_t mask, void *data);

static bool ipc_client_init(struct ipc_client *client, int fd,
                            struct wl_event_loop *loop,
                            ipc_command_func_t handler, void *callback_data,
                            wl_event_loop_fd_func_t event_handler) {
    *client = (struct ipc_client){
        .fd = fd,
        .callback_data = callback_data,
        .command_handler = handler,
    };
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        return false;
    }
    uint32_t mask = WL_EVENT_ERROR | WL_EVENT_HANGUP;
    if (handler) {
        mask |= WL_EVENT_READABLE;
    }
    client->event_source = wl_event_loop_add_fd(loop, fd, mask,
                                                event_handler ? event_handler : ipc_client_handle_event,
                                                client);
    return client->event_source != NULL;
}

static void ipc_client_destroy(struct ipc_client *client) {
    if (client->event_source) {
        wl_event_source_remove(client->event_source);
    }
    if (client->fd >= 0) {
        close(client->fd);
    }
    free(client->output);
    client->event_source = NULL;
    client->fd = -1;
    client->output = NULL;
    client->output_len = 0;
    client->output_offset = 0;
    client->output_capacity = 0;
}

static bool ipc_client_flush(struct ipc_client *client) {
    if (client->disconnect) {
        return false;
    }
    while (client->output_offset < client->output_len) {
        ssize_t written = send(client->fd,
                               client->output + client->output_offset,
                               client->output_len - client->output_offset,
                               MSG_NOSIGNAL);
        if (written > 0) {
            client->output_offset += written;
            continue;
        }
        if (written < 0 && errno == EINTR) {
            continue;
        }
        if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return ipc_client_update_events(client,
                                            client->command_handler != NULL) == 0;
        }
        client->disconnect = true;
        return false;
    }

    client->output_len = 0;
    client->output_offset = 0;
    free(client->output);
    client->output = NULL;
    client->output_capacity = 0;
    if (client->close_after_flush) {
        client->disconnect = true;
        return false;
    }
    return ipc_client_update_events(client, client->command_handler != NULL) == 0;
}

static bool ipc_client_queue(struct ipc_client *client, const char *data,
                             size_t len) {
    if (client->disconnect || len > IPC_OUTPUT_MAX) {
        client->disconnect = true;
        return false;
    }
    if (!ipc_client_flush(client)) {
        client->disconnect = true;
        return false;
    }

    size_t pending = client->output_len - client->output_offset;
    if (len > IPC_OUTPUT_MAX - pending) {
        client->disconnect = true;
        return false;
    }
    if (client->output_offset > 0 &&
        client->output_capacity - client->output_len < len) {
        memmove(client->output, client->output + client->output_offset, pending);
        client->output_len = pending;
        client->output_offset = 0;
    }
    if (client->output_capacity - client->output_len < len) {
        size_t capacity = client->output_capacity ? client->output_capacity : 4096;
        while (capacity - client->output_len < len) {
            if (capacity >= IPC_OUTPUT_MAX) {
                capacity = IPC_OUTPUT_MAX;
                break;
            }
            capacity *= 2;
            if (capacity > IPC_OUTPUT_MAX) {
                capacity = IPC_OUTPUT_MAX;
            }
        }
        char *output = realloc(client->output, capacity);
        if (!output) {
            client->disconnect = true;
            return false;
        }
        client->output = output;
        client->output_capacity = capacity;
    }

    memcpy(client->output + client->output_len, data, len);
    client->output_len += len;
    return ipc_client_flush(client);
}

static bool ipc_client_read_commands(struct ipc_client *client) {
    char buffer[4096];
    ssize_t len;
    do {
        len = read(client->fd, buffer, sizeof(buffer));
    } while (len < 0 && errno == EINTR);

    if (len == 0) {
        client->input_closed = true;
        if (client->input_len == 0) {
            return false;
        }
        client->input[client->input_len] = '\0';
        client->command_handler(client, client->input, client->callback_data);
        client->input_len = 0;
        if (!client->disconnect) {
            client->close_after_flush = true;
            ipc_client_flush(client);
        }
        return false;
    }
    if (len < 0) {
        return errno == EAGAIN || errno == EWOULDBLOCK;
    }

    for (ssize_t i = 0; i < len; i++) {
        char ch = buffer[i];
        if (ch == '\n') {
            client->input[client->input_len] = '\0';
            client->command_handler(client, client->input,
                                    client->callback_data);
            if (client->disconnect) {
                return false;
            }
            client->input_len = 0;
            continue;
        }
        if (client->input_len == IPC_COMMAND_MAX) {
            return false;
        }
        client->input[client->input_len++] = ch;
    }
    return true;
}

static int ipc_client_handle_event(int fd, uint32_t mask, void *data) {
    struct ipc_client *client = data;
    bool readable = mask & WL_EVENT_READABLE;
    (void)fd;

    if ((mask & WL_EVENT_ERROR) && !client->close_after_flush) {
        return -1;
    }
    if (mask & WL_EVENT_WRITABLE) {
        ipc_client_flush(client);
        return client->disconnect ? -1 : 0;
    }
    if (readable) {
        bool reading = ipc_client_read_commands(client);
        if (client->disconnect) {
            return -1;
        }
        if (client->close_after_flush) {
            bool pending = client->output_offset < client->output_len;
            return mask & WL_EVENT_HANGUP && pending ? 0 : -1;
        }
        return reading ? 0 : -1;
    }
    if (mask & WL_EVENT_HANGUP) {
        bool pending = client->output_offset < client->output_len;
        return client->close_after_flush && pending && !client->disconnect ? 0 : -1;
    }
    return client->disconnect ? -1 : 0;
}

#endif /* PLANAR_IPC_CLIENT_H */
