#include "ipc_client.h"

#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "CHECK failed at %s:%d: %s\n", \
                __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

struct command_log {
    size_t count;
    size_t lengths[8];
    char commands[8][IPC_COMMAND_MAX + 1];
};

static void echo_command(struct ipc_client *client, char *command, void *data) {
    struct command_log *log = data;
    CHECK(log->count < 8);
    size_t len = strlen(command);
    log->lengths[log->count] = len;
    memcpy(log->commands[log->count], command, len + 1);
    log->count++;
    CHECK(ipc_client_queue(client, command, len));
    CHECK(ipc_client_queue(client, "\n", 1));
}

static void large_eof_response(struct ipc_client *client, char *command,
                               void *data) {
    struct command_log *log = data;
    CHECK(log->count == 0);
    CHECK(strcmp(command, "large") == 0);
    log->count++;
    size_t len = 64 * 1024;
    char *response = malloc(len);
    CHECK(response);
    memset(response, 'r', len);
    bool queued = ipc_client_queue(client, response, len);
    free(response);
    CHECK(queued || client->close_after_flush);
}

static void init_pair(struct ipc_client *client, struct wl_event_loop *loop,
                      int fds[2], ipc_command_func_t handler, void *data) {
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);
    CHECK(ipc_client_init(client, fds[0], loop, handler, data, NULL));
    int flags = fcntl(fds[0], F_GETFL, 0);
    CHECK(flags >= 0 && (flags & O_NONBLOCK));
}

static void destroy_pair(struct ipc_client *client, struct wl_event_loop *loop,
                         int fds[2]) {
    ipc_client_destroy(client);
    close(fds[1]);
    wl_event_loop_destroy(loop);
}

static void send_all(int fd, const char *data, size_t len) {
    while (len > 0) {
        ssize_t written = send(fd, data, len, MSG_NOSIGNAL);
        CHECK(written > 0);
        data += written;
        len -= written;
    }
}

static void receive_exact(int fd, char *data, size_t len) {
    size_t offset = 0;
    while (offset < len) {
        struct pollfd pfd = {.fd = fd, .events = POLLIN};
        CHECK(poll(&pfd, 1, 1000) == 1);
        ssize_t count = read(fd, data + offset, len - offset);
        CHECK(count > 0);
        offset += count;
    }
}

static void expect_no_output(int fd) {
    char byte;
    ssize_t count = recv(fd, &byte, 1, MSG_DONTWAIT);
    CHECK(count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));
}

static void test_fragmented_and_coalesced_commands(void) {
    struct wl_event_loop *loop = wl_event_loop_create();
    struct ipc_client client;
    struct command_log log = {0};
    int fds[2];
    CHECK(loop);
    init_pair(&client, loop, fds, echo_command, &log);

    const char *fragmented = "get workspaces\n";
    for (size_t i = 0; i < strlen(fragmented); i++) {
        send_all(fds[1], fragmented + i, 1);
        CHECK(ipc_client_handle_event(fds[0], WL_EVENT_READABLE, &client) == 0);
        if (fragmented[i] != '\n') {
            CHECK(log.count == 0);
            CHECK(client.input_len == i + 1);
            expect_no_output(fds[1]);
        }
    }
    CHECK(log.count == 1);
    CHECK(strcmp(log.commands[0], "get workspaces") == 0);
    char output[64];
    receive_exact(fds[1], output, strlen(fragmented));
    CHECK(memcmp(output, fragmented, strlen(fragmented)) == 0);

    const char *coalesced = "one\ntwo\nthree\n";
    send_all(fds[1], coalesced, strlen(coalesced));
    CHECK(ipc_client_handle_event(fds[0], WL_EVENT_READABLE, &client) == 0);
    CHECK(log.count == 4);
    CHECK(strcmp(log.commands[1], "one") == 0);
    CHECK(strcmp(log.commands[2], "two") == 0);
    CHECK(strcmp(log.commands[3], "three") == 0);
    receive_exact(fds[1], output, strlen(coalesced));
    CHECK(memcmp(output, coalesced, strlen(coalesced)) == 0);

    send_all(fds[1], "four\nfive", 9);
    CHECK(ipc_client_handle_event(fds[0], WL_EVENT_READABLE, &client) == 0);
    CHECK(log.count == 5);
    CHECK(client.input_len == 4);
    send_all(fds[1], "-tail\nsix\n", 10);
    CHECK(ipc_client_handle_event(fds[0], WL_EVENT_READABLE, &client) == 0);
    CHECK(log.count == 7);
    CHECK(strcmp(log.commands[5], "five-tail") == 0);
    CHECK(strcmp(log.commands[6], "six") == 0);

    destroy_pair(&client, loop, fds);
}

static void test_unterminated_final_command_at_eof(void) {
    struct wl_event_loop *loop = wl_event_loop_create();
    struct ipc_client client;
    struct command_log log = {0};
    int fds[2];
    CHECK(loop);
    init_pair(&client, loop, fds, echo_command, &log);

    const char *command = "get border_width";
    send_all(fds[1], command, strlen(command));
    CHECK(ipc_client_handle_event(fds[0], WL_EVENT_READABLE, &client) == 0);
    CHECK(log.count == 0);
    CHECK(shutdown(fds[1], SHUT_WR) == 0);
    CHECK(ipc_client_handle_event(fds[0], WL_EVENT_READABLE | WL_EVENT_HANGUP,
                                  &client) != 0);
    CHECK(log.count == 1);
    CHECK(strcmp(log.commands[0], command) == 0);
    CHECK(client.disconnect);
    CHECK(client.output == NULL);

    char output[64];
    receive_exact(fds[1], output, strlen(command) + 1);
    CHECK(memcmp(output, "get border_width\n", strlen(command) + 1) == 0);
    CHECK(client.output == NULL);
    ipc_client_destroy(&client);
    close(fds[1]);

    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);
    memset(&client, 0, sizeof(client));
    memset(&log, 0, sizeof(log));
    CHECK(ipc_client_init(&client, fds[0], loop, echo_command, &log, NULL));
    CHECK(shutdown(fds[1], SHUT_WR) == 0);
    CHECK(ipc_client_handle_event(fds[0], WL_EVENT_READABLE | WL_EVENT_HANGUP,
                                  &client) != 0);
    CHECK(log.count == 0);
    destroy_pair(&client, loop, fds);
}

static void test_backpressured_eof_response(void) {
    struct wl_event_loop *loop = wl_event_loop_create();
    struct ipc_client client;
    struct command_log log = {0};
    int fds[2];
    CHECK(loop);
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);
    int size = 4096;
    CHECK(setsockopt(fds[0], SOL_SOCKET, SO_SNDBUF, &size, sizeof(size)) == 0);
    CHECK(ipc_client_init(&client, fds[0], loop, large_eof_response, &log, NULL));

    send_all(fds[1], "large", 5);
    CHECK(ipc_client_handle_event(fds[0], WL_EVENT_READABLE, &client) == 0);
    CHECK(shutdown(fds[1], SHUT_WR) == 0);
    int result = ipc_client_handle_event(fds[0], WL_EVENT_READABLE, &client);
    CHECK(result != 0);
    CHECK(log.count == 1);
    CHECK(client.close_after_flush);

    size_t received = 0;
    char buffer[4096];
    size_t iterations = 0;
    while (!client.disconnect) {
        struct pollfd pfd = {.fd = fds[1], .events = POLLIN};
        CHECK(poll(&pfd, 1, 1000) == 1);
        ssize_t count = read(fds[1], buffer, sizeof(buffer));
        CHECK(count > 0);
        received += count;
        result = ipc_client_handle_event(fds[0], WL_EVENT_WRITABLE, &client);
        CHECK(result == 0 || client.disconnect);
        CHECK(++iterations < 10000);
    }
    while (received < 64 * 1024) {
        ssize_t count = read(fds[1], buffer, sizeof(buffer));
        CHECK(count > 0);
        received += count;
    }
    CHECK(received == 64 * 1024);
    CHECK(client.output == NULL);
    ipc_client_destroy(&client);
    close(fds[1]);
    wl_event_loop_destroy(loop);
}

static void test_command_boundaries(void) {
    struct wl_event_loop *loop = wl_event_loop_create();
    struct ipc_client client;
    struct command_log log = {0};
    int fds[2];
    CHECK(loop);
    init_pair(&client, loop, fds, echo_command, &log);

    char *command = malloc(IPC_COMMAND_MAX + 2);
    CHECK(command);
    memset(command, 'x', IPC_COMMAND_MAX);
    command[IPC_COMMAND_MAX] = '\n';
    send_all(fds[1], command, IPC_COMMAND_MAX + 1);
    CHECK(ipc_client_handle_event(fds[0], WL_EVENT_READABLE, &client) == 0);
    CHECK(log.count == 1);
    CHECK(log.lengths[0] == IPC_COMMAND_MAX);
    char *output = malloc(IPC_COMMAND_MAX + 1);
    CHECK(output);
    receive_exact(fds[1], output, IPC_COMMAND_MAX + 1);
    CHECK(memcmp(output, command, IPC_COMMAND_MAX + 1) == 0);

    command[IPC_COMMAND_MAX] = 'x';
    command[IPC_COMMAND_MAX + 1] = '\n';
    send_all(fds[1], command, IPC_COMMAND_MAX + 2);
    CHECK(ipc_client_handle_event(fds[0], WL_EVENT_READABLE, &client) != 0);
    ipc_client_destroy(&client);
    char byte;
    ssize_t count = read(fds[1], &byte, 1);
    CHECK(count == 0 || (count < 0 && errno == ECONNRESET));
    CHECK(log.count == 1);

    free(output);
    free(command);
    close(fds[1]);
    wl_event_loop_destroy(loop);
}

static void test_partial_writes_and_cleanup(void) {
    struct wl_event_loop *loop = wl_event_loop_create();
    struct ipc_client client;
    int fds[2];
    CHECK(loop);
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);
    int size = 4096;
    CHECK(setsockopt(fds[0], SOL_SOCKET, SO_SNDBUF, &size, sizeof(size)) == 0);
    CHECK(ipc_client_init(&client, fds[0], loop, NULL, NULL, NULL));

    size_t len = 64 * 1024;
    char *expected = malloc(len);
    char *received = malloc(len);
    CHECK(expected && received);
    for (size_t i = 0; i < len; i++) {
        expected[i] = (char)(i % 251);
    }
    CHECK(ipc_client_queue(&client, expected, len));
    CHECK(client.output_len - client.output_offset > 0);
    CHECK(client.output_len - client.output_offset <= IPC_OUTPUT_MAX);

    size_t offset = 0;
    while (client.output_offset < client.output_len) {
        struct pollfd pfd = {.fd = fds[1], .events = POLLIN};
        CHECK(poll(&pfd, 1, 1000) == 1);
        ssize_t count = read(fds[1], received + offset, len - offset);
        CHECK(count > 0);
        offset += count;
        CHECK(ipc_client_handle_event(fds[0], WL_EVENT_WRITABLE, &client) == 0);
    }
    while (offset < len) {
        ssize_t count = read(fds[1], received + offset, len - offset);
        CHECK(count > 0);
        offset += count;
    }
    CHECK(memcmp(received, expected, len) == 0);
    CHECK(client.output == NULL);
    CHECK(client.output_capacity == 0);

    free(received);
    free(expected);
    destroy_pair(&client, loop, fds);
}

static void test_output_overflow_disconnects(void) {
    struct wl_event_loop *loop = wl_event_loop_create();
    struct ipc_client client;
    int fds[2];
    CHECK(loop);
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);
    int size = 4096;
    CHECK(setsockopt(fds[0], SOL_SOCKET, SO_SNDBUF, &size, sizeof(size)) == 0);
    CHECK(ipc_client_init(&client, fds[0], loop, NULL, NULL, NULL));

    char chunk[4096] = {0};
    size_t accepted = 0;
    bool overflow = false;
    for (size_t i = 0; i < IPC_OUTPUT_MAX / sizeof(chunk) + 3; i++) {
        if (!ipc_client_queue(&client, chunk, sizeof(chunk))) {
            overflow = true;
            break;
        }
        accepted += sizeof(chunk);
        CHECK(client.output_len - client.output_offset <= IPC_OUTPUT_MAX);
        CHECK(client.output_capacity <= IPC_OUTPUT_MAX);
    }
    CHECK(overflow);
    CHECK(client.disconnect);
    CHECK(client.output_len - client.output_offset <= IPC_OUTPUT_MAX);
    CHECK(ipc_client_handle_event(fds[0], WL_EVENT_WRITABLE, &client) != 0);
    CHECK(!ipc_client_queue(&client, chunk, sizeof(chunk)));
    ipc_client_destroy(&client);
    CHECK(client.output == NULL);
    CHECK(client.output_capacity == 0);
    CHECK(client.fd == -1);

    size_t received = 0;
    char buffer[4096];
    ssize_t count;
    while ((count = read(fds[1], buffer, sizeof(buffer))) > 0) {
        received += count;
        CHECK(received <= accepted);
    }
    CHECK(count == 0);
    CHECK(received <= accepted);
    close(fds[1]);
    wl_event_loop_destroy(loop);
}

int main(void) {
    test_fragmented_and_coalesced_commands();
    test_unterminated_final_command_at_eof();
    test_backpressured_eof_response();
    test_command_boundaries();
    test_partial_writes_and_cleanup();
    test_output_overflow_disconnects();
    puts("ipc_client_test: all tests passed");
    return 0;
}
