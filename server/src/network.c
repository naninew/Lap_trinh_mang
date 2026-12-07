#include "network.h"
#include "handler.h"

#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#ifndef _WIN32
    #include <errno.h>
    #include <sys/select.h>
#endif

static ClientSession g_sessions[MAX_CLIENTS];

static bool socket_would_block(void) {
#ifdef _WIN32
    int err = WSAGetLastError();
    return (err == WSAEWOULDBLOCK || err == WSAEINPROGRESS || err == WSAEINTR);
#else
    return (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR);
#endif
}

static bool socket_interrupted(void) {
#ifdef _WIN32
    return (WSAGetLastError() == WSAEINTR);
#else
    return (errno == EINTR);
#endif
}

static bool set_nonblocking(socket_t fd) {
#ifdef _WIN32
    u_long mode = 1;
    return (ioctlsocket(fd, FIONBIO, &mode) == 0);
#else
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) return false;
    return (fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0);
#endif
}

/* Gửi toàn bộ byte kể cả khi socket ở chế độ non-blocking. */
static bool send_all(socket_t fd, const void *buf, size_t len) {
    const char *p = (const char *)buf;
    size_t total = 0;
    while (total < len) {
        int n = send(fd, p + total, (int)(len - total), 0);
        if (n > 0) {
            total += (size_t)n;
            continue;
        }
        if (n < 0 && socket_interrupted()) continue;
        if (n < 0 && socket_would_block()) {
            fd_set wfds;
            FD_ZERO(&wfds);
            FD_SET(fd, &wfds);
            struct timeval tv = {1, 0};
            if (select((int)(fd + 1), NULL, &wfds, NULL, &tv) <= 0) return false;
            continue;
        }
        return false;
    }
    return true;
}

bool net_send_raw_bytes(ClientSession *sess, const void *data, size_t len) {
    if (!sess || !sess->active || !data || len == 0) return false;
    return send_all(sess->fd, data, len);
}

bool net_send_line(ClientSession *sess, const char *fmt, ...) {
    if (!sess || !sess->active || !fmt) return false;
    char buf[BUFFER_SIZE];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf) - 2, fmt, ap);
    va_end(ap);
    if (n < 0) return false;

    size_t len = (size_t)n;
    if (len >= sizeof(buf) - 2) len = sizeof(buf) - 3;
    buf[len++] = '\n';
    buf[len] = '\0';
    return send_all(sess->fd, buf, len);
}

bool net_init(void) {
#ifdef _WIN32
    WSADATA wsa;
    return (WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
#else
    return true;
#endif
}

void net_cleanup(void) {
#ifdef _WIN32
    WSACleanup();
#endif
}

socket_t net_create_server(int port) {
    socket_t fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd == INVALID_SOCK) return INVALID_SOCK;

    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons((uint16_t)port);

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        fprintf(stderr, "[LỖI] Cổng %d đang được sử dụng.\n", port);
        CLOSE_SOCK(fd);
        return INVALID_SOCK;
    }

    if (listen(fd, 16) != 0) {
        CLOSE_SOCK(fd);
        return INVALID_SOCK;
    }

    set_nonblocking(fd);
    return fd;
}

ClientSession* net_find_session_by_username(const char *username) {
    if (!username || username[0] == '\0') return NULL;
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (g_sessions[i].active && g_sessions[i].logged_in &&
            strcmp(g_sessions[i].username, username) == 0) {
            return &g_sessions[i];
        }
    }
    return NULL;
}

ClientSession* net_find_session_by_fd(socket_t fd) {
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (g_sessions[i].active && g_sessions[i].fd == fd) {
            return &g_sessions[i];
        }
    }
    return NULL;
}

ClientSession* net_get_session(int idx) {
    if (idx < 0 || idx >= MAX_CLIENTS) return NULL;
    return &g_sessions[idx];
}

static void close_session(ClientSession *sess) {
    if (!sess || !sess->active) return;
    handler_on_disconnect(sess);
    CLOSE_SOCK(sess->fd);
    memset(sess, 0, sizeof(ClientSession));
}

static void accept_new_client(socket_t server_fd) {
    struct sockaddr_in client_addr;
    socklen_t addr_len = sizeof(client_addr);
    socket_t new_fd = accept(server_fd, (struct sockaddr *)&client_addr, &addr_len);
    if (new_fd == INVALID_SOCK) return;

    set_nonblocking(new_fd);
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (!g_sessions[i].active) {
            memset(&g_sessions[i], 0, sizeof(ClientSession));
            g_sessions[i].fd = new_fd;
            g_sessions[i].active = true;
            g_sessions[i].state = USER_STATE_DISCONNECTED;
            inet_ntop(AF_INET, &client_addr.sin_addr, g_sessions[i].ip, sizeof(g_sessions[i].ip));
            g_sessions[i].port = ntohs(client_addr.sin_port);
            printf("[+] Client mới kết nối từ %s:%d (fd=%d)\n",
                   g_sessions[i].ip, g_sessions[i].port, (int)new_fd);
            return;
        }
    }
    CLOSE_SOCK(new_fd);
}

static void read_from_client(ClientSession *sess) {
    int space = (int)(sizeof(sess->rx_buf) - sess->rx_len - 1);
    if (space <= 0) {
        fprintf(stderr, "[CẢNH BÁO] Dòng lệnh quá dài từ fd %d - đóng kết nối\n", (int)sess->fd);
        close_session(sess);
        return;
    }

    int bytes = recv(sess->fd, sess->rx_buf + sess->rx_len, space, 0);
    if (bytes == 0) {
        close_session(sess);
        return;
    }
    if (bytes < 0) {
        if (!socket_would_block()) close_session(sess);
        return;
    }

    sess->rx_len += (size_t)bytes;
    sess->rx_buf[sess->rx_len] = '\0';

    /* Tách luồng byte TCP theo ký tự xuống dòng '\n' */
    char *nl;
    while (sess->active && (nl = strchr(sess->rx_buf, '\n')) != NULL) {
        *nl = '\0';
        size_t line_len = (size_t)(nl - sess->rx_buf);
        if (line_len > 0 && sess->rx_buf[line_len - 1] == '\r') {
            sess->rx_buf[line_len - 1] = '\0';
        }

        if (sess->rx_buf[0] != '\0') {
            handler_process_line(sess, sess->rx_buf);
        }

        if (!sess->active) break;
        size_t consumed = line_len + 1;
        memmove(sess->rx_buf, sess->rx_buf + consumed, sess->rx_len - consumed);
        sess->rx_len -= consumed;
        sess->rx_buf[sess->rx_len] = '\0';
    }
}

void net_run_loop(socket_t server_fd) {
    memset(g_sessions, 0, sizeof(g_sessions));
    printf("[*] Server đang chạy vòng lặp select()...\n");

    while (1) {
        fd_set read_fds;
        FD_ZERO(&read_fds);
        FD_SET(server_fd, &read_fds);
        socket_t max_fd = server_fd;

        for (int i = 0; i < MAX_CLIENTS; i++) {
            if (g_sessions[i].active) {
                FD_SET(g_sessions[i].fd, &read_fds);
                if (g_sessions[i].fd > max_fd) max_fd = g_sessions[i].fd;
            }
        }

        int activity = select((int)(max_fd + 1), &read_fds, NULL, NULL, NULL);
        if (activity < 0) {
            if (socket_interrupted()) continue;
            break;
        }

        if (FD_ISSET(server_fd, &read_fds)) {
            accept_new_client(server_fd);
        }

        for (int i = 0; i < MAX_CLIENTS; i++) {
            if (g_sessions[i].active && FD_ISSET(g_sessions[i].fd, &read_fds)) {
                read_from_client(&g_sessions[i]);
            }
        }
    }
}
