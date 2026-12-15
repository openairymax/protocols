// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file mcp_transport.c
 * @brief MCP Transport Layer Implementation
 *
 * Implements STDIO and HTTP+SSE transport for MCP protocol.
 *
 * P2-24: This file is POSIX-only (Unix sockets, select(), STDIO transport).
 * The CMake build system excludes it from Windows builds via
 * PROTOCOLS_ENABLE_MCP_TRANSPORT=OFF. The cJSON-based MCP core
 * (mcp_v1_adapter.c) remains cross-platform.
 */
// @owner: team-B

#ifndef _WIN32
/* P2-24: POSIX-only transport layer; excluded from Windows builds at CMake level */

#include "mcp_transport_internal.h"

#include "airy_rt.h"
#include "atomic_compat.h"
#include "airy_memory.h"
#include "types.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "logging.h"

mcp_transport_config_t mcp_transport_config_stdio_default(void)
{
    mcp_transport_config_t cfg;
    AIRY_MEMSET(&cfg, 0, sizeof(cfg));
    cfg.type = MCP_TRANSPORT_STDIO;
    cfg.read_timeout_ms = 30000;
    cfg.write_timeout_ms = 30000;
    cfg.max_message_size = 10 * 1024 * 1024;
    cfg.config.stdio.input_fd = STDIN_FILENO;
    cfg.config.stdio.output_fd = STDOUT_FILENO;
    return cfg;
}

mcp_transport_config_t mcp_transport_config_http_default(const char *base_url)
{
    mcp_transport_config_t cfg;
    AIRY_MEMSET(&cfg, 0, sizeof(cfg));
    cfg.type = MCP_TRANSPORT_HTTP_SSE;
    cfg.read_timeout_ms = 30000;
    cfg.write_timeout_ms = 30000;
    cfg.max_message_size = 10 * 1024 * 1024;
    cfg.config.http.base_url = base_url;
    cfg.config.http.sse_endpoint = "/sse";
    cfg.config.http.post_endpoint = "/messages";
    cfg.config.http.reconnect_interval_ms = 5000;
    cfg.config.http.max_reconnect_attempts = 10;
    return cfg;
}

mcp_transport_t *mcp_transport_create(const mcp_transport_config_t *config)
{
    if (!config) {
        AIRY_LOG_ERROR("transport_create called with NULL config");
        return NULL;
    }

    mcp_transport_t *t = (mcp_transport_t *)AIRY_CALLOC(1, sizeof(mcp_transport_t));
    if (!t) {
        AIRY_LOG_ERROR("transport allocation failed, size=%zu", sizeof(mcp_transport_t));
        return NULL;
    }

    t->type = config->type;
    t->state = MCP_TRANSPORT_DISCONNECTED;
    t->on_message = config->on_message;
    t->on_error = config->on_error;
    t->on_state_change = config->on_state_change;
    t->user_data = config->user_data;
    t->read_timeout_ms = config->read_timeout_ms > 0 ? config->read_timeout_ms : 30000;
    t->write_timeout_ms = config->write_timeout_ms > 0 ? config->write_timeout_ms : 30000;
    t->max_message_size =
        config->max_message_size > 0 ? config->max_message_size : (10 * 1024 * 1024);
    atomic_init(&t->running, 0);

    t->recv_buffer_capacity = 65536;
    t->recv_buffer = (char *)AIRY_MALLOC(t->recv_buffer_capacity);
    if (!t->recv_buffer) {
        AIRY_LOG_ERROR("recv_buffer allocation failed, capacity=%zu", t->recv_buffer_capacity);
        AIRY_FREE(t);
        return NULL;
    }
    t->recv_buffer_size = 0;

    if (t->type == MCP_TRANSPORT_STDIO) {
        t->input_fd =
            config->config.stdio.input_fd > 0 ? config->config.stdio.input_fd : STDIN_FILENO;
        t->output_fd =
            config->config.stdio.output_fd > 0 ? config->config.stdio.output_fd : STDOUT_FILENO;
    } else if (t->type == MCP_TRANSPORT_HTTP_SSE) {
        if (config->config.http.base_url) {
            t->base_url = AIRY_STRDUP(config->config.http.base_url);
            const char *url = config->config.http.base_url;
            const char *host_start = url;
            if (strncmp(url, "http://", 7) == 0)
                host_start = url + 7;
            else if (strncmp(url, "https://", 8) == 0)
                host_start = url + 8;
            const char *path_start = strchr(host_start, '/');
            size_t host_len = path_start ? (size_t)(path_start - host_start) : strlen(host_start);
            char *host = (char *)AIRY_MALLOC(host_len + 1);
            if (host) {
                __builtin_memcpy(host, host_start, host_len);
                host[host_len] = '\0';
                t->host_header = host;
            }
        }
        if (config->config.http.api_key) {
            t->api_key = AIRY_STRDUP(config->config.http.api_key);
        }
        t->sse_endpoint = config->config.http.sse_endpoint ?
                              AIRY_STRDUP(config->config.http.sse_endpoint) :
                              AIRY_STRDUP("/sse");
        t->post_endpoint = config->config.http.post_endpoint ?
                               AIRY_STRDUP(config->config.http.post_endpoint) :
                               AIRY_STRDUP("/messages");
        t->reconnect_interval_ms = config->config.http.reconnect_interval_ms > 0 ?
                                       config->config.http.reconnect_interval_ms :
                                       5000;
        t->max_reconnect_attempts = config->config.http.max_reconnect_attempts > 0 ?
                                        config->config.http.max_reconnect_attempts :
                                        10;
        t->http_socket = -1;
    }

    return t;
}

void mcp_transport_destroy(mcp_transport_t *transport)
{
    if (!transport)
        return;

    if (atomic_load_explicit(&transport->running, memory_order_acquire)) {
        mcp_transport_stop(transport);
    }

    if (transport->http_socket >= 0) {
        close(transport->http_socket);
    }

    AIRY_FREE(transport->base_url);
    AIRY_FREE(transport->host_header);
    AIRY_FREE(transport->api_key);
    AIRY_FREE(transport->sse_endpoint);
    AIRY_FREE(transport->post_endpoint);
    AIRY_FREE(transport->recv_buffer);
    AIRY_FREE(transport);
}

mcp_transport_state_t
mcp_trans_state(const mcp_transport_t *transport)
{
    if (!transport)
        return MCP_TRANSPORT_DISCONNECTED;
    return transport->state;
}

// clang-format off
mcp_transport_type_t
mcp_trans_type(const mcp_transport_t *transport)
// clang-format on
{
    if (!transport)
        return MCP_TRANSPORT_STDIO;
    return transport->type;
}

const char *mcp_trans_state_str(mcp_transport_state_t state)
{
    switch (state) {
    case MCP_TRANSPORT_DISCONNECTED:
        return "disconnected";
    case MCP_TRANSPORT_CONNECTING:
        return "connecting";
    case MCP_TRANSPORT_CONNECTED:
        return "connected";
    case MCP_TRANSPORT_ERROR:
        return "error";
    default:
        return "unknown";
    }
}

const char *mcp_trans_type_str(mcp_transport_type_t type)
{
    switch (type) {
    case MCP_TRANSPORT_STDIO:
        return "stdio";
    case MCP_TRANSPORT_HTTP_SSE:
        return "http+sse";
    case MCP_TRANSPORT_STREAMABLE_HTTP:
        return "streamable-http";
    default:
        return "unknown";
    }
}

#endif /* _WIN32 */
