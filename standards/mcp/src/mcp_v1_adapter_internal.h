// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file mcp_v1_adapter_internal.h
 * @brief Internal types and cross-file declarations shared by the MCP v1.0 adapter split files.
 */

#ifndef MCP_V1_ADAPTER_INTERNAL_H
#define MCP_V1_ADAPTER_INTERNAL_H

#include "mcp_v1_adapter.h"
#include "mcp_transport.h"
#include "airy_memory.h"
#include "error.h"
#include "types.h"
#include "unified_protocol.h"

#include <cjson/cJSON.h>

#include <cjson_helpers.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "logging.h"
#include "safe_string_utils.h"

typedef struct {
    mcp_tool_t tool;
    mcp_tool_handler_t handler;
    void *user_data;
} mcp_tool_entry_t;

typedef struct {
    mcp_resource_t resource;
    mcp_resource_handler_t handler;
    void *user_data;
} mcp_resource_entry_t;

typedef struct {
    mcp_prompt_t prompt;
    mcp_prompt_handler_t handler;
    void *user_data;
} mcp_prompt_entry_t;

struct mcp_v1_context_s {
    mcp_v1_config_t config;

    mcp_tool_entry_t *tools;
    size_t tool_count;
    size_t tool_capacity;

    mcp_resource_entry_t *resources;
    size_t resource_count;
    size_t resource_capacity;

    mcp_resource_template_t *resource_templates;
    size_t template_count;
    size_t template_capacity;

    mcp_prompt_entry_t *prompts;
    size_t prompt_count;
    size_t prompt_capacity;

    mcp_sampling_handler_t sampling_handler;
    void *sampling_user_data;

    mcp_completion_handler_t completion_handler;
    void *completion_user_data;

    mcp_progress_callback_t progress_callback;
    void *progress_user_data;

    mcp_log_callback_t log_callback;
    void *log_user_data;

    mcp_log_level_t log_level;

    mcp_transport_t *transport;

    uint64_t request_counter;

    mcp_stream_config_t stream_config;
    int stream_active;
};

/* 定长缓冲区拼接统一走下面的 mcp_fmt_append：截断即停在末尾，不越界。 */

typedef struct {
    char *buf;
    size_t size;
    size_t off;
} mcp_list_t;

/* 定长缓冲区追加格式化内容：返回新的写入偏移；截断时停在 size-1，
 * 保证拼接出的 JSON 始终以 NUL 结尾且不越界。 */
static inline size_t mcp_fmt_vappend(char *buf, size_t size, size_t off, const char *fmt,
                                     va_list ap)
{
    if (!buf || size == 0)
        return 0;
    if (off >= size)
        off = size - 1;
    int n = vsnprintf(buf + off, size - off, fmt, ap);
    if (n < 0)
        return off;
    return (size_t)n >= size - off ? size - 1 : off + (size_t)n;
}

static inline size_t mcp_fmt_append(char *buf, size_t size, size_t off, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    size_t rc = mcp_fmt_vappend(buf, size, off, fmt, ap);
    va_end(ap);
    return rc;
}

static inline size_t mcp_list_append(mcp_list_t *l, const char *fmt, ...)
{
    if (!l || !l->buf || l->size == 0)
        return 0;
    va_list ap;
    va_start(ap, fmt);
    l->off = mcp_fmt_vappend(l->buf, l->size, l->off, fmt, ap);
    va_end(ap);
    return l->off;
}

static inline int mcp_list_open(mcp_list_t *l, size_t n, size_t per, const char *head)
{
    l->size = 4096 + n * per;
    l->buf = AIRY_MALLOC(l->size);
    l->off = 0;
    if (!l->buf) {
        airy_err_push_ex(AIRY_ERR_NULL_POINTER, __FILE__, __LINE__, __func__,
                         "mcp_v1_adapter: null pointer");
        return AIRY_ERR_NULL_POINTER;
    }
    l->off = mcp_fmt_append(l->buf, l->size, l->off, "%s", head);
    return 0;
}

static inline char *mcp_list_close(mcp_list_t *l)
{
    l->off = mcp_list_append(l, "]}");
    return l->buf;
}

/* Helpers shared across files (was static; now external linkage) */
char *json_string_escape(const char *str);
char *strdup_safe(const char *s);
void emit_sse_line(mcp_stream_callback_t callback, void *user_data, const char *field,
                   const char *value);
int emit_sse_event(mcp_stream_callback_t callback, void *user_data, const char *event_type,
                   const char *json_data);
const char *mcp_type_str(mcp_content_type_t type);
void mcp_v1_context_clear(mcp_v1_context_t *ctx);

/* sampling/createMessage 与 completion/complete 的 JSON 入口：能力已由
 * 配置通告，方法必须可路由，不能落成 Method not found。 */
int mcp_v1_route_sampling(mcp_v1_context_t *ctx, const char *params_json, char **response_json);
int mcp_v1_route_completion(mcp_v1_context_t *ctx, const char *params_json, char **response_json);

#endif /* MCP_V1_ADAPTER_INTERNAL_H */
