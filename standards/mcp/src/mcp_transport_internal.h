// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file mcp_transport_internal.h
 * @brief MCP 传输层内部结构定义
 *
 * 自 mcp_transport.c 拆出（0.1.21 G24），供传输配置/生命周期与 POSIX
 * I/O 两个翻译单元共享传输句柄状态；仅内部使用，不进入公共包含面。
 */
// @owner: team-B

#ifndef MCP_TRANSPORT_INTERNAL_H
#define MCP_TRANSPORT_INTERNAL_H

#include "mcp_transport.h"
#include "atomic_compat.h"

#include <stddef.h>
#include <stdint.h>

struct mcp_transport {
    mcp_transport_type_t type;
    mcp_transport_state_t state;
    mcp_transport_message_fn on_message;
    mcp_transport_error_fn on_error;
    mcp_transport_state_fn on_state_change;
    void *user_data;
    uint32_t read_timeout_ms;
    uint32_t write_timeout_ms;
    size_t max_message_size;
    int input_fd;
    int output_fd;
    char *base_url;
    char *host_header;
    char *api_key;
    char *sse_endpoint;
    char *post_endpoint;
    uint32_t reconnect_interval_ms;
    uint32_t max_reconnect_attempts;
    int http_socket;
    char *recv_buffer;
    size_t recv_buffer_size;
    size_t recv_buffer_capacity;
    atomic_int running;
};

#endif /* MCP_TRANSPORT_INTERNAL_H */
