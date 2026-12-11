// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file mcp_v1_adapter_sampling.c
 * @brief MCP v1.0 sampling and event domain (sampling/completion/progress/cancel and streaming variants).
 */

#include "mcp_v1_adapter_internal.h"

int mcp_v1_handle_sampling(mcp_v1_context_t *ctx, const mcp_sampling_params_t *params,
                           mcp_sampling_result_t *result)
{
    if (!ctx || !params || !result) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "mcp_v1_handle_sampling: failed");
        return AIRY_ERR_UNKNOWN;
    }
    if (!ctx->sampling_handler) {
        AIRY_LOG_WARN("sampling handler not registered, cannot handle sampling request");
        airy_err_push_ex(AIRY_ERR_INVALID_PARAM, __FILE__, __LINE__, __func__,
                         "mcp_v1_adapter: invalid parameter");
        return AIRY_ERR_INVALID_PARAM;
    }
    if (!(ctx->config.capabilities & MCP_CAP_SAMPLING)) {
        AIRY_LOG_WARN("sampling capability not enabled, caps=0x%x", ctx->config.capabilities);
        airy_err_push_ex(AIRY_ERR_NULL_POINTER, __FILE__, __LINE__, __func__,
                         "mcp_v1_adapter: null pointer");
        return AIRY_ERR_NULL_POINTER;
    }

    ctx->sampling_handler(params, result, ctx->sampling_user_data);
    return 0;
}

int mcp_v1_handle_completion(mcp_v1_context_t *ctx, const mcp_completion_request_t *request,
                             mcp_completion_result_t *result)
{
    if (!ctx || !request || !result) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "mcp_v1_handle_completion: failed");
        return AIRY_ERR_UNKNOWN;
    }
    if (!ctx->completion_handler) {
        airy_err_push_ex(AIRY_ERR_INVALID_PARAM, __FILE__, __LINE__, __func__,
                         "mcp_v1_adapter: invalid parameter");
        return AIRY_ERR_INVALID_PARAM;
    }

    ctx->completion_handler(request, result, ctx->completion_user_data);
    return 0;
}

int mcp_v1_send_progress(mcp_v1_context_t *ctx, const char *progress_token, double progress,
                         double total)
{
    if (!ctx || !progress_token) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "mcp_v1_send_progress: IO error");
        return AIRY_ERR_UNKNOWN;
    }
    if (ctx->progress_callback) {
        ctx->progress_callback(progress_token, progress, total, ctx->progress_user_data);
    }
    return 0;
}

int mcp_v1_notify_cancelled(mcp_v1_context_t *ctx, const char *request_id, const char *reason)
{
    if (!ctx || !request_id) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "mcp_v1_notify_cancelled: failed");
        return AIRY_ERR_UNKNOWN;
    }
    if (ctx->log_callback) {
        ctx->log_callback(MCP_LOG_INFO, "mcp", reason ? reason : "Request cancelled",
                          ctx->log_user_data);
    }
    return 0;
}

int mcp_v1_handle_sampling_streaming(mcp_v1_context_t *ctx, const mcp_sampling_params_t *params,
                                     mcp_stream_callback_t callback, void *user_data)
{
    if (!ctx || !params || !callback) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "mcp_v1_handle_sampling_streaming: failed");
        return AIRY_ERR_UNKNOWN;
    }
    if (!ctx->sampling_handler) {
        AIRY_LOG_WARN("sampling handler not registered for streaming request");
        airy_err_push_ex(AIRY_ERR_INVALID_PARAM, __FILE__, __LINE__, __func__,
                         "mcp_v1_adapter: invalid parameter");
        return AIRY_ERR_INVALID_PARAM;
    }
    if (!(ctx->config.capabilities & MCP_CAP_SAMPLING)) {
        AIRY_LOG_WARN("sampling capability not enabled for streaming, caps=0x%x",
                 ctx->config.capabilities);
        return AIRY_ERR_NULL_POINTER;
    }

    mcp_stream_event_t start_event;
    mcp_stream_event_init(&start_event, MCP_STREAM_EVENT_PROGRESS,
                          "{\"status\":\"sampling_started\"}");
    start_event.progress = 0;
    start_event.total = 100;
    callback(&start_event, user_data);
    AIRY_FREE(start_event.event_data);
    start_event.event_data = NULL;

    mcp_sampling_result_t result;
    AIRY_MEMSET(&result, 0, sizeof(result));

    ctx->sampling_handler(params, &result, ctx->sampling_user_data);

    if (result.content && result.content_count > 0) {
        for (size_t i = 0; i < result.content_count; i++) {
            if (result.content[i].text && result.content[i].text[0]) {
                size_t text_len = strlen(result.content[i].text);
                size_t offset = 0;
                while (offset < text_len) {
                    size_t chunk_size = 128;
                    if (offset + chunk_size > text_len)
                        chunk_size = text_len - offset;

                    char chunk_buf[256];
                    __builtin_memcpy(chunk_buf, result.content[i].text + offset, chunk_size);
                    chunk_buf[chunk_size] = '\0';

                    char *escaped_chunk = json_string_escape(chunk_buf);
                    char *model_esc = json_string_escape(result.model ? result.model : "unknown");
                    char sse_data[512];
                    snprintf(sse_data, sizeof(sse_data),
                             "{\"model\":%s,\"delta\":{\"type\":\"text\",\"text\":\"%s\"},"
                             "\"index\":%zu}",
                             model_esc, escaped_chunk, i);
                    AIRY_FREE(escaped_chunk);
                    AIRY_FREE(model_esc);
                    emit_sse_event(callback, user_data, "sampling/chunk", sse_data);

                    offset += chunk_size;

                    double pct = (double)offset / (double)(text_len > 0 ? text_len : 1) * 90.0;
                    mcp_stream_event_t progress_evt;
                    mcp_stream_event_init(&progress_evt, MCP_STREAM_EVENT_PROGRESS, NULL);
                    progress_evt.progress = pct;
                    progress_evt.total = 100;
                    callback(&progress_evt, user_data);
                    AIRY_FREE(progress_evt.event_data);
                }
            }
        }
    }

    char *model_esc = json_string_escape(result.model ? result.model : "unknown");
    char *stop_esc = json_string_escape(result.stop_reason ? result.stop_reason : "end_turn");
    char final_result[2048];
    snprintf(final_result, sizeof(final_result),
             "{\"model\":%s,\"stopReason\":%s,\"stoppedEarly\":%s}", model_esc, stop_esc,
             result.stopped_early ? "true" : "false");
    AIRY_FREE(model_esc);
    model_esc = NULL;
    AIRY_FREE(stop_esc);
    stop_esc = NULL;
    emit_sse_event(callback, user_data, "sampling/result", final_result);

    mcp_stream_event_t done_event;
    mcp_stream_event_init(&done_event, MCP_STREAM_EVENT_DONE, "Sampling complete");
    done_event.progress = 100;
    done_event.total = 100;
    callback(&done_event, user_data);
    AIRY_FREE(done_event.event_data);

    mcp_sampling_result_destroy(&result);
    return 0;
}

/* ---- sampling / completion 的 JSON 路由 -------------------------------- */

static char *err_json(int code, const char *msg)
{
    size_t need = strlen(msg) + 64;
    char *json = AIRY_MALLOC(need);

    if (json)
        snprintf(json, need, "{\"error\":{\"code\":%d,\"message\":\"%s\"}}", code, msg);
    return json;
}

static char *dup_string(const cJSON *item)
{
    if (!cJSON_IsString(item) || !item->valuestring)
        return NULL;
    return AIRY_STRDUP(item->valuestring);
}

static int msg_parse(const cJSON *arr, mcp_sampling_params_t *p)
{
    int n = cJSON_GetArraySize(arr);

    if (n <= 0)
        return 0;
    p->messages = AIRY_CALLOC((size_t)n, sizeof(*p->messages));
    if (!p->messages)
        return AIRY_ERR_OUT_OF_MEMORY;

    const cJSON *m = NULL;
    cJSON_ArrayForEach(m, arr) {
        const cJSON *role = cJSON_GetObjectItem(m, "role");
        const cJSON *text = cJSON_GetObjectItem(cJSON_GetObjectItem(m, "content"), "text");
        mcp_sampling_message_t *slot = &p->messages[p->message_count];

        if (!cJSON_IsString(role))
            continue;
        slot->role = AIRY_STRDUP(role->valuestring);
        if (cJSON_IsString(text)) {
            slot->content = AIRY_CALLOC(1, sizeof(*slot->content));
            if (slot->content) {
                slot->content[0].type = MCP_CONTENT_TEXT;
                slot->content[0].text = AIRY_STRDUP(text->valuestring);
                slot->content_count = 1;
            }
        }
        p->message_count++;
    }
    return 0;
}

static void sampling_free(mcp_sampling_params_t *p)
{
    for (size_t i = 0; i < p->message_count; i++) {
        AIRY_FREE(p->messages[i].role);
        mcp_content_destroy(p->messages[i].content, p->messages[i].content_count);
    }
    AIRY_FREE(p->messages);
    AIRY_FREE(p->model);
    AIRY_FREE(p->stop_sequences_json);
    AIRY_MEMSET(p, 0, sizeof(*p));
}

static int sampling_parse(const cJSON *root, mcp_sampling_params_t *p)
{
    const cJSON *model = cJSON_GetObjectItem(root, "model");
    const cJSON *mt = cJSON_GetObjectItem(root, "maxTokens");
    const cJSON *temp = cJSON_GetObjectItem(root, "temperature");
    const cJSON *top_p = cJSON_GetObjectItem(root, "topP");

    p->model = dup_string(model);
    if (cJSON_IsNumber(mt))
        p->max_tokens = mt->valueint;
    if (cJSON_IsNumber(temp))
        p->temperature = temp->valuedouble;
    if (cJSON_IsNumber(top_p))
        p->top_p = top_p->valuedouble;
    return msg_parse(cJSON_GetObjectItem(root, "messages"), p);
}

static char *sampling_json(const mcp_sampling_result_t *r)
{
    mcp_list_t list;
    const mcp_content_t *c = r->content_count > 0 ? &r->content[0] : NULL;
    size_t per = (c && c->text ? strlen(c->text) : 0) + 256;

    if (mcp_list_open(&list, 1, per, "{") != 0)
        return NULL;
    char *model = json_string_escape(r->model ? r->model : "unknown");
    mcp_list_append(&list, "\"model\":%s,\"role\":\"assistant\",\"content\":", model ? model : "\"\"");
    AIRY_FREE(model);

    /* MCP CreateMessageResult.content 是单个 Content 对象，取首个内容项。 */
    char *text = json_string_escape(c && c->text ? c->text : "");
    mcp_list_append(&list, "{\"type\":\"%s\",\"text\":%s}",
                    c ? mcp_type_str(c->type) : "text", text ? text : "\"\"");
    AIRY_FREE(text);
    if (r->stop_reason) {
        char *stop = json_string_escape(r->stop_reason);
        mcp_list_append(&list, ",\"stopReason\":%s", stop ? stop : "\"\"");
        AIRY_FREE(stop);
    }
    mcp_list_append(&list, "}");
    return list.buf;
}

int mcp_v1_route_sampling(mcp_v1_context_t *ctx, const char *params_json, char **response_json)
{
    if (!ctx || !response_json) {
        airy_err_push_ex(AIRY_ERR_INVALID_PARAM, __FILE__, __LINE__, __func__,
                         "mcp_v1_route_sampling: failed");
        return AIRY_ERR_INVALID_PARAM;
    }
    if (!ctx->sampling_handler) {
        *response_json = err_json(-32601, "sampling not supported");
        return 0;
    }

    mcp_sampling_params_t params;
    AIRY_MEMSET(&params, 0, sizeof(params));
    cJSON *root = cJSON_Parse(params_json ? params_json : "{}");
    if (!root) {
        *response_json = err_json(-32602, "invalid sampling params");
        return 0;
    }
    int rc = sampling_parse(root, &params);
    cJSON_Delete(root);
    if (rc != 0) {
        sampling_free(&params);
        *response_json = err_json(-32603, "out of memory");
        return 0;
    }

    mcp_sampling_result_t result;
    AIRY_MEMSET(&result, 0, sizeof(result));
    rc = mcp_v1_handle_sampling(ctx, &params, &result);
    sampling_free(&params);
    if (rc != 0) {
        mcp_sampling_result_destroy(&result);
        *response_json = err_json(-32603, "sampling handler failed");
        return 0;
    }
    *response_json = sampling_json(&result);
    mcp_sampling_result_destroy(&result);
    return *response_json ? 0 : AIRY_ERR_OUT_OF_MEMORY;
}

static void completion_free(mcp_completion_request_t *req)
{
    AIRY_FREE(req->ref.reference_type);
    AIRY_FREE(req->ref.ref_name);
    AIRY_FREE(req->ref.ref_uri);
    AIRY_FREE(req->argument_name);
    AIRY_FREE(req->prefix);
    AIRY_MEMSET(req, 0, sizeof(*req));
}

static void completion_parse(const cJSON *root, mcp_completion_request_t *req)
{
    const cJSON *ref = cJSON_GetObjectItem(root, "ref");
    const cJSON *arg = cJSON_GetObjectItem(root, "argument");

    req->ref.reference_type = dup_string(cJSON_GetObjectItem(ref, "type"));
    req->ref.ref_name = dup_string(cJSON_GetObjectItem(ref, "name"));
    req->ref.ref_uri = dup_string(cJSON_GetObjectItem(ref, "uri"));
    req->argument_name = dup_string(cJSON_GetObjectItem(arg, "name"));
    req->prefix = dup_string(cJSON_GetObjectItem(arg, "value"));
}

static char *completion_json(const mcp_completion_result_t *r)
{
    mcp_list_t list;
    size_t per = 128;

    for (size_t i = 0; i < r->value_count; i++)
        per += r->values[i] ? strlen(r->values[i]) : 0;

    if (mcp_list_open(&list, r->value_count, per, "{\"completion\":{\"values\":[") != 0)
        return NULL;
    for (size_t i = 0; i < r->value_count; i++) {
        char *value = json_string_escape(r->values[i] ? r->values[i] : "");
        if (i > 0)
            mcp_list_append(&list, ",");
        mcp_list_append(&list, "%s", value ? value : "\"\"");
        AIRY_FREE(value);
    }
    mcp_list_append(&list, "]");
    if (r->total > 0)
        mcp_list_append(&list, ",\"total\":%d", r->total);
    mcp_list_append(&list, ",\"hasMore\":%s}}", r->has_more ? "true" : "false");
    return list.buf;
}

int mcp_v1_route_completion(mcp_v1_context_t *ctx, const char *params_json, char **response_json)
{
    if (!ctx || !response_json) {
        airy_err_push_ex(AIRY_ERR_INVALID_PARAM, __FILE__, __LINE__, __func__,
                         "mcp_v1_route_completion: failed");
        return AIRY_ERR_INVALID_PARAM;
    }
    if (!ctx->completion_handler) {
        *response_json = err_json(-32601, "completion not supported");
        return 0;
    }

    mcp_completion_request_t req;
    AIRY_MEMSET(&req, 0, sizeof(req));
    cJSON *root = cJSON_Parse(params_json ? params_json : "{}");
    if (!root) {
        *response_json = err_json(-32602, "invalid completion params");
        return 0;
    }
    completion_parse(root, &req);
    cJSON_Delete(root);
    if (!req.ref.reference_type || !req.argument_name) {
        completion_free(&req);
        *response_json = err_json(-32602, "invalid completion params");
        return 0;
    }

    mcp_completion_result_t result;
    AIRY_MEMSET(&result, 0, sizeof(result));
    int rc = mcp_v1_handle_completion(ctx, &req, &result);
    completion_free(&req);
    if (rc != 0) {
        mcp_completion_result_destroy(&result);
        *response_json = err_json(-32603, "completion handler failed");
        return 0;
    }
    *response_json = completion_json(&result);
    mcp_completion_result_destroy(&result);
    return *response_json ? 0 : AIRY_ERR_OUT_OF_MEMORY;
}
