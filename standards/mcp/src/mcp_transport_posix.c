// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file mcp_transport_posix.c
 * @brief MCP 传输层 POSIX I/O 实现：连接建立、消息收发与超时行读取
 *
 * 自 mcp_transport.c 拆出（0.1.21 G24）。P2-24：仅 POSIX 构建启用，包含
 * Unix fd、select()、socket 与 getaddrinfo；Windows 由 CMake 关闭该域。
 */
// @owner: team-B

#ifndef _WIN32

#include "mcp_transport_internal.h"

#include "airy_rt.h"
#include "atomic_compat.h"
#include "airy_memory.h"
#include "types.h"

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#include "../../../../commons/utils/error/error.h"

#include "logging.h"

static void set_state(mcp_transport_t *t, mcp_transport_state_t new_state)
{
    if (!t)
        return;
    mcp_transport_state_t old = t->state;
    t->state = new_state;
    if (t->on_state_change && old != new_state) {
        t->on_state_change(new_state, t->user_data);
    }
}

static void notify_error(mcp_transport_t *t, int code, const char *msg)
{
    if (t && t->on_error)
        t->on_error(code, msg, t->user_data);
}

static int read_line(int fd, char *buf, size_t buf_size, uint32_t timeout_ms)
{
    size_t pos = 0;
    struct timeval tv;
    fd_set fds;

    while (pos < buf_size - 1) {
        FD_ZERO(&fds);
        FD_SET(fd, &fds);
        tv.tv_sec = timeout_ms / 1000;
        tv.tv_usec = (timeout_ms % 1000) * 1000;

        int ret = select(fd + 1, &fds, NULL, NULL, &tv);
        if (ret <= 0) {
            if (ret == 0) {
                AIRY_LOG_WARN("read_line timeout after %u ms, fd=%d", timeout_ms, fd);
                return AIRY_ERR_INVALID_PARAM;
            }
            AIRY_LOG_ERROR("read_line select failed, fd=%d", fd);
            return AIRY_EINVAL;
        }

        char c;
        ssize_t n = read(fd, &c, 1);
        if (n <= 0) {
            airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__, "read: failed");
            return AIRY_ERR_UNKNOWN;
        }

        if (c == '\n') {
            buf[pos] = '\0';
            return (int)pos;
        }
        if (c != '\r') {
            buf[pos++] = c;
        }
    }
    buf[pos] = '\0';
    return (int)pos;
}

static int write_all(int fd, const char *buf, size_t len, uint32_t timeout_ms)
{
    struct timeval tv;
    fd_set fds;
    size_t written = 0;

    while (written < len) {
        FD_ZERO(&fds);
        FD_SET(fd, &fds);
        tv.tv_sec = timeout_ms / 1000;
        tv.tv_usec = (timeout_ms % 1000) * 1000;

        int ret = select(fd + 1, NULL, &fds, NULL, &tv);
        if (ret <= 0) {
            if (ret == 0) {
                AIRY_LOG_WARN("write_all timeout after %u ms, fd=%d, written=%zu/%zu", timeout_ms, fd,
                         written, len);
                return AIRY_ERR_INVALID_PARAM;
            }
            AIRY_LOG_ERROR("write_all select failed, fd=%d", fd);
            return AIRY_EINVAL;
        }

        ssize_t n = write(fd, buf + written, len - written);
        if (n <= 0) {
            airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__, "write: failed");
            return AIRY_ERR_UNKNOWN;
        }
        written += (size_t)n;
    }
    return 0;
}

static int start_stdio(mcp_transport_t *t)
{
    int flags = fcntl(t->input_fd, F_GETFL, 0);
    if (flags >= 0)
        fcntl(t->input_fd, F_SETFL, flags & ~O_NONBLOCK);
    atomic_store_explicit(&t->running, 1, memory_order_seq_cst);
    set_state(t, MCP_TRANSPORT_CONNECTED);
    return 0;
}

static int parse_http_url(mcp_transport_t *t, char *host, size_t host_size, int *port)
{
    if (!t->base_url) {
        AIRY_LOG_ERROR("HTTP transport requires base_url, type=%d", t->type);
        notify_error(t, -1, "HTTP transport requires base_url");
        set_state(t, MCP_TRANSPORT_ERROR);
        return AIRY_EINVAL;
    }

    *port = 80;
    char *url_copy = AIRY_STRDUP(t->base_url);
    if (!url_copy) {
        AIRY_LOG_ERROR("url_copy allocation failed for base_url=%s", t->base_url);
        set_state(t, MCP_TRANSPORT_ERROR);
        return AIRY_EINVAL;
    }

    char *host_start = url_copy;
    if (strncmp(url_copy, "https://", 8) == 0) {
        host_start = url_copy + 8;
        *port = 443;
    } else if (strncmp(url_copy, "http://", 7) == 0) {
        host_start = url_copy + 7;
    }

    char *port_sep = strchr(host_start, ':');
    char *path_sep = strchr(host_start, '/');

    if (port_sep && (!path_sep || port_sep < path_sep)) {
        *port_sep = '\0';
        *port = (int)strtol(port_sep + 1, NULL, 10);
    }
    if (path_sep)
        *path_sep = '\0';
    snprintf(host, host_size, "%s", host_start);
    AIRY_FREE(url_copy);
    return 0;
}

static int http_connect(mcp_transport_t *t, const char *host, int port)
{
    struct addrinfo hints, *result;
    AIRY_MEMSET(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%d", port);

    int gai_err = getaddrinfo(host, port_str, &hints, &result);
    if (gai_err != 0) {
        AIRY_LOG_ERROR("DNS resolution failed: host=%s, port=%s, error=%s", host, port_str,
                       gai_strerror(gai_err));
        char err_msg[256];
        snprintf(err_msg, sizeof(err_msg), "DNS resolution failed: %s", gai_strerror(gai_err));
        notify_error(t, -2, err_msg);
        set_state(t, MCP_TRANSPORT_ERROR);
        return AIRY_EIO;
    }

    int sock = socket(result->ai_family, result->ai_socktype, result->ai_protocol);
    if (sock < 0) {
        AIRY_LOG_ERROR("socket creation failed: host=%s, port=%d, errno=%d", host, port, errno);
        notify_error(t, -3, "Socket creation failed");
        freeaddrinfo(result);
        set_state(t, MCP_TRANSPORT_ERROR);
        return AIRY_EINVAL;
    }

    struct timeval tv;
    tv.tv_sec = t->read_timeout_ms / 1000;
    tv.tv_usec = (t->read_timeout_ms % 1000) * 1000;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    if (connect(sock, result->ai_addr, result->ai_addrlen) < 0) {
        AIRY_LOG_ERROR("connection failed: host=%s, port=%d, errno=%d", host, port, errno);
        char err_msg[256];
        snprintf(err_msg, sizeof(err_msg), "Connection failed: %s", strerror(errno));
        notify_error(t, -4, err_msg);
        close(sock);
        freeaddrinfo(result);
        set_state(t, MCP_TRANSPORT_ERROR);
        return AIRY_EINVAL;
    }

    freeaddrinfo(result);
    t->http_socket = sock;
    atomic_store_explicit(&t->running, 1, memory_order_seq_cst);
    set_state(t, MCP_TRANSPORT_CONNECTED);
    return 0;
}

static int start_http(mcp_transport_t *t)
{
    char host[256] = {0};
    int port = 80;
    int ret = parse_http_url(t, host, sizeof(host), &port);
    if (ret != 0)
        return ret;
    return http_connect(t, host, port);
}

int mcp_transport_start(mcp_transport_t *transport)
{
    if (!transport) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "mcp_transport_start: failed");
        return AIRY_ERR_UNKNOWN;
    }
    if (transport->state == MCP_TRANSPORT_CONNECTED)
        return 0;

    set_state(transport, MCP_TRANSPORT_CONNECTING);

    if (transport->type == MCP_TRANSPORT_STDIO)
        return start_stdio(transport);

    if (transport->type == MCP_TRANSPORT_HTTP_SSE ||
        transport->type == MCP_TRANSPORT_STREAMABLE_HTTP)
        return start_http(transport);

    set_state(transport, MCP_TRANSPORT_ERROR);
    return AIRY_EINVAL;
}

int mcp_transport_stop(mcp_transport_t *transport)
{
    if (!transport) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "mcp_transport_stop: failed");
        return AIRY_ERR_UNKNOWN;
    }

    atomic_store_explicit(&transport->running, 0, memory_order_seq_cst);

    if (transport->http_socket >= 0) {
        close(transport->http_socket);
        transport->http_socket = -1;
    }

    set_state(transport, MCP_TRANSPORT_DISCONNECTED);
    return 0;
}

static int send_stdio(mcp_transport_t *t, const char *message, size_t length)
{
    char header[32];
    int header_len = snprintf(header, sizeof(header), "Content-Length: %zu\r\n\r\n", length);

    if (write_all(t->output_fd, header, (size_t)header_len, t->write_timeout_ms) < 0) {
        notify_error(t, -10, "Failed to write message header");
        set_state(t, MCP_TRANSPORT_ERROR);
        return AIRY_ERR_NULL_POINTER;
    }

    if (write_all(t->output_fd, message, length, t->write_timeout_ms) < 0) {
        notify_error(t, -11, "Failed to write message body");
        set_state(t, MCP_TRANSPORT_ERROR);
        return AIRY_ERR_NULL_POINTER;
    }

    return 0;
}

static int http_build_req(mcp_transport_t *t, char *request, size_t request_size, size_t body_len)
{
    const char *path = t->post_endpoint ? t->post_endpoint : "/messages";
    int req_len = snprintf(request, request_size,
                           "POST %s HTTP/1.1\r\n"
                           "Host: %s\r\n"
                           "Content-Type: application/json\r\n"
                           "Content-Length: %zu\r\n"
                           "%s%s%s"
                           "\r\n",
                           path, t->host_header ? t->host_header : "localhost", body_len,
                           t->api_key ? "Authorization: Bearer " : "",
                           t->api_key ? t->api_key : "", t->api_key ? "\r\n" : "");
    if (req_len < 0 || (size_t)req_len >= request_size)
        return -1;
    return req_len;
}

static int send_http(mcp_transport_t *t, const char *message, size_t length)
{
    if (t->http_socket < 0)
        return AIRY_ERR_NULL_POINTER;

    char request[4096];
    int req_len = http_build_req(t, request, sizeof(request), length);
    if (req_len < 0)
        return AIRY_ERR_INVALID_PARAM;

    if (write_all(t->http_socket, request, (size_t)req_len, t->write_timeout_ms) < 0) {
        notify_error(t, -12, "Failed to send HTTP request header");
        return AIRY_ERR_NULL_POINTER;
    }

    if (write_all(t->http_socket, message, length, t->write_timeout_ms) < 0) {
        notify_error(t, -13, "Failed to send HTTP request body");
        return AIRY_ERR_INVALID_PARAM;
    }

    return 0;
}

int mcp_transport_send(mcp_transport_t *transport, const char *message, size_t length)
{
    if (!transport || !message || length == 0) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "mcp_transport_send: IO error");
        return AIRY_ERR_UNKNOWN;
    }
    if (transport->state != MCP_TRANSPORT_CONNECTED) {
        AIRY_LOG_WARN("send attempted on non-connected transport, state=%d", transport->state);
        return AIRY_ERR_NOT_FOUND;
    }

    if (transport->type == MCP_TRANSPORT_STDIO)
        return send_stdio(transport, message, length);

    if (transport->type == MCP_TRANSPORT_HTTP_SSE ||
        transport->type == MCP_TRANSPORT_STREAMABLE_HTTP)
        return send_http(transport, message, length);

    return AIRY_EINVAL;
}

static int stdio_read_body(mcp_transport_t *t, size_t content_length, uint32_t timeout_ms,
                           char **out)
{
    char *body = (char *)AIRY_MALLOC(content_length + 1);
    if (!body) {
        airy_err_push_ex(AIRY_ERR_OUT_OF_MEMORY, __FILE__, __LINE__, __func__,
                         "AIRY_MALLOC: allocation failed");
        return AIRY_ERR_OUT_OF_MEMORY;
    }

    size_t total_read = 0;
    while (total_read < content_length) {
        struct timeval tv;
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(t->input_fd, &fds);
        tv.tv_sec = timeout_ms / 1000;
        tv.tv_usec = (timeout_ms % 1000) * 1000;

        int ret = select(t->input_fd + 1, &fds, NULL, NULL, &tv);
        if (ret <= 0) {
            AIRY_FREE(body);
            return ret == 0 ? -2 : -1;
        }

        ssize_t n = read(t->input_fd, body + total_read, content_length - total_read);
        if (n <= 0) {
            AIRY_FREE(body);
            return AIRY_EINVAL;
        }
        total_read += (size_t)n;
    }

    body[content_length] = '\0';
    *out = body;
    return 0;
}

static int recv_stdio(mcp_transport_t *t, char **out_message, size_t *out_length, uint32_t timeout_ms)
{
    char header_buf[256];
    int hdr_result = read_line(t->input_fd, header_buf, sizeof(header_buf), timeout_ms);
    if (hdr_result < 0) {
        if (hdr_result == -2)
            return AIRY_ERR_IO;
        notify_error(t, -20, "Failed to read message header");
        return AIRY_EINVAL;
    }

    size_t content_length = 0;
    if (strncmp(header_buf, "Content-Length: ", 15) == 0) {
        content_length = (size_t)atol(header_buf + 15);
    } else {
        return AIRY_EINVAL;
    }

    char empty_line[4];
    read_line(t->input_fd, empty_line, sizeof(empty_line), timeout_ms);

    if (content_length == 0 || content_length > t->max_message_size) {
        AIRY_LOG_WARN("invalid content_length=%zu, max=%zu", content_length,
                      t->max_message_size);
        notify_error(t, -21, "Invalid content length");
        return AIRY_EINVAL;
    }

    int ret = stdio_read_body(t, content_length, timeout_ms, out_message);
    if (ret != 0)
        return ret;
    *out_length = content_length;
    return 0;
}

static int recv_http_sse(mcp_transport_t *t, char **out_message, size_t *out_length, uint32_t timeout_ms)
{
    if (t->http_socket < 0)
        return AIRY_ERR_NULL_POINTER;

    char line_buf[8192];
    for (;;) {
        int line_result = read_line(t->http_socket, line_buf, sizeof(line_buf), timeout_ms);
        if (line_result < 0) {
            airy_err_push_ex(AIRY_ERR_TIMEOUT, __FILE__, __LINE__, __func__,
                             "read_line: timeout");
            return AIRY_ERR_TIMEOUT;
        }

        if (strncmp(line_buf, "data: ", 6) == 0) {
            const char *data = line_buf + 6;
            size_t data_len = strlen(data);
            char *msg = (char *)AIRY_MALLOC(data_len + 1);
            if (!msg) {
                airy_err_push_ex(AIRY_ERR_OUT_OF_MEMORY, __FILE__, __LINE__, __func__,
                                 "if: allocation failed");
                return AIRY_ERR_OUT_OF_MEMORY;
            }
            __builtin_memcpy(msg, data, data_len);
            msg[data_len] = '\0';
            *out_message = msg;
            *out_length = data_len;
            return 0;
        }

        if (strncmp(line_buf, "event: ", 7) == 0 || line_buf[0] == '\0')
            continue;

        return AIRY_EINVAL;
    }
}

int mcp_trans_receive(mcp_transport_t *transport, char **out_message, size_t *out_length, uint32_t timeout_ms)
{
    if (!transport || !out_message || !out_length) {
        airy_err_push_ex(AIRY_ERR_TIMEOUT, __FILE__, __LINE__, __func__,
                         "mcp_trans_receive: timeout");
        return AIRY_ERR_TIMEOUT;
    }
    if (transport->state != MCP_TRANSPORT_CONNECTED) {
        AIRY_LOG_WARN("send attempted on non-connected transport, state=%d", transport->state);
        return AIRY_ERR_NOT_FOUND;
    }

    *out_message = NULL;
    *out_length = 0;

    if (transport->type == MCP_TRANSPORT_STDIO)
        return recv_stdio(transport, out_message, out_length, timeout_ms);

    if (transport->type == MCP_TRANSPORT_HTTP_SSE ||
        transport->type == MCP_TRANSPORT_STREAMABLE_HTTP)
        return recv_http_sse(transport, out_message, out_length, timeout_ms);

    return AIRY_EINVAL;
}

#endif /* _WIN32 */
