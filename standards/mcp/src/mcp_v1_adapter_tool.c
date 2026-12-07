// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file mcp_v1_adapter_tool.c
 * @brief MCP v1.0 tool domain (tools/list, tools/call and their streaming variants).
 */

#include "mcp_v1_adapter_internal.h"

/* 把执行结果打包成 MCP content 响应。容量按转义后最坏长度（每字节 6 字符）
 * 预留，定长估算在长文本上会静默截断并产出不合法 JSON。 */
static char *mcp_pack(mcp_content_t *results, size_t count, bool is_error)
{
    size_t size = 64;
    for (size_t i = 0; i < count; i++) {
        size_t text_len = results[i].text ? strlen(results[i].text) : 0;
        if (text_len > (SIZE_MAX - size) / 6)
            return NULL;
        size += text_len * 6 + strlen(mcp_type_str(results[i].type)) + 64;
    }
    char *buf = AIRY_MALLOC(size);
    if (!buf)
        return NULL;
    size_t off = safe_fmt_append(buf, size, 0, "{\"isError\":%s,\"content\":[",
                                is_error ? "true" : "false");
    for (size_t i = 0; i < count; i++) {
        if (i > 0)
            off = safe_fmt_append(buf, size, off, ",");
        char *text_esc = json_string_escape(results[i].text);
        off = safe_fmt_append(buf, size, off, "{\"type\":\"%s\",\"text\":%s}",
                             mcp_type_str(results[i].type), text_esc ? text_esc : "\"\"");
        AIRY_FREE(text_esc);
    }
    off = safe_fmt_append(buf, size, off, "]}");
    return buf;
}

/* 未注册工具的错误响应。text 必须是已带引号的转义串，格式串里不能再套
 * 一层引号，否则输出 "Tool not found: ""name"" 这类非法 JSON。 */
static char *tool_not_found_json(const char *name)
{
    static const char prefix[] = "Tool not found: ";
    size_t name_len = strlen(name);
    size_t prefix_len = sizeof(prefix) - 1;
    char *raw = AIRY_MALLOC(prefix_len + name_len + 1);
    if (!raw)
        return NULL;
    __builtin_memcpy(raw, prefix, prefix_len);
    __builtin_memcpy(raw + prefix_len, name, name_len + 1);

    char *text = json_string_escape(raw);
    AIRY_FREE(raw);
    if (!text)
        return NULL;

    size_t need = strlen(text) + 96;
    char *json = AIRY_MALLOC(need);
    if (json)
        snprintf(json, need,
                 "{\"isError\":true,\"content\":[{\"type\":\"text\",\"text\":%s}]}", text);
    AIRY_FREE(text);
    return json;
}

int mcp_v1_handle_tools_list(mcp_v1_context_t *ctx, char **response_json)
{
    if (!ctx || !response_json) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "mcp_v1_handle_tools_list: failed");
        return AIRY_ERR_UNKNOWN;
    }

    mcp_list_t list;
    int rc = mcp_list_open(&list, ctx->tool_count, 512, "{\"tools\":[");
    if (rc != 0)
        return rc;

    for (size_t i = 0; i < ctx->tool_count; i++) {
        if (i > 0)
            mcp_list_append(&list, ",");
        char *name = json_string_escape(ctx->tools[i].tool.name);
        char *desc = json_string_escape(ctx->tools[i].tool.description);
        mcp_list_append(&list, "{\"name\":%s,\"description\":%s,\"inputSchema\":%s}", name, desc,
                        ctx->tools[i].tool.input_schema_json ?
                            ctx->tools[i].tool.input_schema_json :
                            "{}");
        AIRY_FREE(name);
        AIRY_FREE(desc);
    }

    *response_json = mcp_list_close(&list);
    return 0;
}

int mcp_v1_handle_tools_call(mcp_v1_context_t *ctx, const char *name, const char *arguments_json,
                             char **response_json)
{
    if (!ctx || !name || !response_json) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "mcp_v1_handle_tools_call: failed");
        return AIRY_ERR_UNKNOWN;
    }

    mcp_tool_entry_t *found = NULL;
    for (size_t i = 0; i < ctx->tool_count; i++) {
        if (strcmp(ctx->tools[i].tool.name, name) == 0) {
            found = &ctx->tools[i];
            break;
        }
    }

    if (!found) {
        AIRY_LOG_WARN("tool not found: name=%s, tool_count=%zu", name, ctx->tool_count);
        *response_json = tool_not_found_json(name);
        airy_err_push_ex(AIRY_ERR_INVALID_PARAM, __FILE__, __LINE__, __func__,
                         "mcp_v1_adapter: invalid parameter");
        return AIRY_ERR_INVALID_PARAM;
    }

    mcp_content_t *results = NULL;
    size_t result_count = 0;
    bool is_error = false;

    if (!found->handler) {
        AIRY_LOG_WARN("tool handler not registered: name=%s", name);
        const char *resp_text = "{\"isError\":true,\"content\":[{\"type\":\"text\",\"text\":"
                                "\"Tool handler not registered\"}]}";
        *response_json = AIRY_STRDUP(resp_text);
        airy_err_push_ex(AIRY_ERR_INVALID_PARAM, __FILE__, __LINE__, __func__,
                         "mcp_v1_adapter: tool handler not registered");
        return *response_json ? AIRY_ERR_INVALID_PARAM : AIRY_ERR_NULL_POINTER;
    }

    found->handler(name, arguments_json, &results, &result_count, &is_error, found->user_data);

    if (result_count > (SIZE_MAX - 4096) / 1024) {
        mcp_content_destroy(results, result_count);
        airy_err_push_ex(AIRY_ERR_OVERFLOW, __FILE__, __LINE__, __func__,
                         "mcp_v1_adapter: result_count overflow");
        return AIRY_ERR_OVERFLOW;
    }
    char *buf = mcp_pack(results, result_count, is_error);
    if (!buf) {
        mcp_content_destroy(results, result_count);
        airy_err_push_ex(AIRY_ERR_NULL_POINTER, __FILE__, __LINE__, __func__,
                         "mcp_v1_adapter: null pointer");
        return AIRY_ERR_NULL_POINTER;
    }
    *response_json = buf;

    mcp_content_destroy(results, result_count);
    return 0;
}

int mcp_v1_handle_tools_call_streaming(mcp_v1_context_t *ctx, const char *name,
                                       const char *arguments_json, mcp_stream_callback_t callback,
                                       void *user_data)
{
    if (!ctx || !name || !callback) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "mcp_v1_handle_tools_call_streaming: failed");
        return AIRY_ERR_UNKNOWN;
    }

    mcp_stream_event_t start_event;
    mcp_stream_event_init(&start_event, MCP_STREAM_EVENT_PROGRESS, "{\"status\":\"started\"}");
    start_event.progress = 0;
    start_event.total = 100;
    callback(&start_event, user_data);
    AIRY_FREE(start_event.event_data);
    start_event.event_data = NULL;

    mcp_tool_entry_t *found = NULL;
    for (size_t i = 0; i < ctx->tool_count; i++) {
        if (strcmp(ctx->tools[i].tool.name, name) == 0) {
            found = &ctx->tools[i];
            break;
        }
    }

    if (!found) {
        char *error_json = tool_not_found_json(name);
        if (error_json) {
            emit_sse_event(callback, user_data, "tools/call/result", error_json);
            AIRY_FREE(error_json);
        }

        mcp_stream_event_t done_event;
        mcp_stream_event_init(&done_event, MCP_STREAM_EVENT_ERROR, "Tool not found");
        done_event.progress = 0;
        done_event.total = 100;
        callback(&done_event, user_data);
        AIRY_FREE(done_event.event_data);
        airy_err_push_ex(AIRY_ERR_INVALID_PARAM, __FILE__, __LINE__, __func__,
                         "mcp_v1_adapter: invalid parameter");
        return AIRY_ERR_INVALID_PARAM;
    }

    mcp_content_t *results = NULL;
    size_t result_count = 0;
    bool is_error = false;

    if (!found->handler) {
        emit_sse_event(callback, user_data, "tools/call/result",
                       "{\"isError\":true,\"content\":[{\"type\":\"text\",\"text\":"
                       "\"Tool handler not registered\"}]}");

        mcp_stream_event_t done_event;
        mcp_stream_event_init(&done_event, MCP_STREAM_EVENT_ERROR, "Tool handler not registered");
        done_event.progress = 0;
        done_event.total = 100;
        callback(&done_event, user_data);
        AIRY_FREE(done_event.event_data);
        airy_err_push_ex(AIRY_ERR_INVALID_PARAM, __FILE__, __LINE__, __func__,
                         "mcp_v1_adapter: tool handler not registered");
        return AIRY_ERR_INVALID_PARAM;
    }

    found->handler(name, arguments_json, &results, &result_count, &is_error, found->user_data);

    for (size_t i = 0; i < result_count; i++) {
        size_t buf_size = 512 + (results[i].text ? strlen(results[i].text) : 0);
        char *chunk_json = AIRY_MALLOC(buf_size);
        if (chunk_json) {
            const char *type_str = mcp_type_str(results[i].type);
            snprintf(chunk_json, buf_size, "{\"index\":%zu,\"type\":\"%s\",\"partial\":true}", i,
                     type_str);

            size_t text_len = results[i].text ? strlen(results[i].text) : 0;
            size_t offset = 0;
            while (offset < text_len) {
                size_t chunk_size = 128;
                if (offset + chunk_size > text_len)
                    chunk_size = text_len - offset;

                char chunk_buf[256];
                __builtin_memcpy(chunk_buf, results[i].text + offset, chunk_size);
                chunk_buf[chunk_size] = '\0';

                char *escaped_chunk = json_string_escape(chunk_buf);
                if (escaped_chunk) {
                    const char *prefix = offset == 0 ? chunk_json : "";
                    size_t need = strlen(prefix) + strlen("{\"delta\":{\"text\":") +
                                  strlen(escaped_chunk) + strlen("}}") + 1;
                    char *sse_data = AIRY_MALLOC(need);
                    if (sse_data) {
                        /* escaped_chunk 已自带首尾引号，不能再套一层引号。 */
                        snprintf(sse_data, need, "%s{\"delta\":{\"text\":%s}}", prefix,
                                 escaped_chunk);
                        emit_sse_event(callback, user_data, "tools/call/chunk", sse_data);
                        AIRY_FREE(sse_data);
                    }
                    AIRY_FREE(escaped_chunk);
                }
                offset += chunk_size;

                double pct = (double)offset / (double)(text_len > 0 ? text_len : 1) * 80.0;
                mcp_stream_event_t progress_evt;
                mcp_stream_event_init(&progress_evt, MCP_STREAM_EVENT_PROGRESS, NULL);
                progress_evt.progress = pct;
                progress_evt.total = 100;
                callback(&progress_evt, user_data);
                AIRY_FREE(progress_evt.event_data);
            }

            AIRY_FREE(chunk_json);
        }
    }

    char *final_json = mcp_pack(results, result_count, is_error);
    if (final_json) {
        emit_sse_event(callback, user_data, "tools/call/result", final_json);
        AIRY_FREE(final_json);
    }

    mcp_stream_event_t done_event;
    mcp_stream_event_init(&done_event, is_error ? MCP_STREAM_EVENT_ERROR : MCP_STREAM_EVENT_DONE,
                          is_error ? "completed with errors" : "completed successfully");
    done_event.progress = 100;
    done_event.total = 100;
    callback(&done_event, user_data);
    AIRY_FREE(done_event.event_data);

    mcp_content_destroy(results, result_count);
    return 0;
}
