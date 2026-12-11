// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file a2a_v03_adapter_cb.c
 * @brief A2A v0.3 protocol adapter callback domain (codec/connection/transport/request handling).
 */

#include "a2a_v03_adapter_internal.h"

#include "airy_memory.h"
#include "error.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "logging.h"

/* A2A v03 protocol message frame header constants */
#define A2A_V03_FRAME_MAGIC "A2A/0.3"
#define A2A_V03_FRAME_HDR_SEP "\r\n"
#define A2A_V03_FRAME_END "\r\n\r\n"
#define A2A_V03_FRAME_HDR_MAX 256

/* O-24：连接必须完成一次握手/能力协商，成功后才允许置 connected。 */
#define A2A_V03_HANDSHAKE_TIMEOUT_MS 5000u
#define A2A_V03_HANDSHAKE_BODY_MAX 512u

/* 按 A2A v0.3 帧格式发送一帧（握手复用发送路径，计入统计）。 */
static int a2a_write_frame(struct a2a_v03_adapter_s *adapter, const void *payload,
                           size_t size)
{
    char header[A2A_V03_FRAME_HDR_MAX];
    int hdr_len = snprintf(header, sizeof(header),
                           A2A_V03_FRAME_MAGIC A2A_V03_FRAME_HDR_SEP
                           "Content-Length: %zu" A2A_V03_FRAME_HDR_SEP
                           "Content-Type: application/json" A2A_V03_FRAME_END,
                           size);
    int rc;

    if (hdr_len <= 0 || (size_t)hdr_len >= sizeof(header))
        return AIRY_ERR_OVERFLOW;
    rc = adapter->transport_write(adapter->transport_ctx, header, (size_t)hdr_len);
    if (rc != AIRY_OK)
        return AIRY_ERR_IO;
    rc = adapter->transport_write(adapter->transport_ctx, payload, size);
    if (rc != AIRY_OK)
        return AIRY_ERR_IO;
    adapter->bytes_sent += (uint64_t)size + (uint64_t)hdr_len;
    adapter->messages_sent++;
    return AIRY_OK;
}

/* 在定长缓冲中查找字面量（避免依赖 GNU memmem）。 */
static int a2a_buf_contains(const char *buf, size_t len, const char *needle)
{
    size_t nlen = strlen(needle);
    size_t i;

    if (!buf || nlen == 0u || len < nlen)
        return 0;
    for (i = 0; i + nlen <= len; i++) {
        if (memcmp(buf + i, needle, nlen) == 0)
            return 1;
    }
    return 0;
}

/* 从握手响应中读取对端能力位（数值形态）。缺失返回 0。 */
static uint32_t a2a_parse_remote_caps(const char *buf, size_t len)
{
    static const char key[] = "\"capabilities\"";
    size_t klen = sizeof(key) - 1u;
    size_t i;

    if (!buf || len < klen)
        return 0u;
    for (i = 0; i + klen <= len; i++) {
        if (memcmp(buf + i, key, klen) != 0)
            continue;
        i += klen;
        while (i < len && (buf[i] == ' ' || buf[i] == '\t' || buf[i] == ':'))
            i++;
        if (i >= len || buf[i] < '0' || buf[i] > '9')
            return 0u;
        return (uint32_t)strtoul(buf + i, NULL, 10);
    }
    return 0u;
}

/* 握手/能力协商：写请求 → 读响应 → 校验结果并求能力交集。 */
static int a2a_handshake(struct a2a_v03_adapter_s *adapter, const char *endpoint)
{
    char body[A2A_V03_HANDSHAKE_BODY_MAX];
    uint32_t local_caps = adapter->config.capabilities
                              ? adapter->config.capabilities
                              : (uint32_t)(A2A_CAP_TASK_EXECUTION | A2A_CAP_STREAMING |
                                           A2A_CAP_NEGOTIATION);
    uint32_t remote_caps;
    uint32_t timeout = adapter->config.default_timeout_ms;
    void *resp = NULL;
    size_t resp_len = 0;
    int n;
    int rc;

    if (!adapter->transport_read) {
        AIRY_LOG_WARN("a2a connect refused: read transport required for handshake");
        airy_err_push_ex(AIRY_ENOTCONN, __FILE__, __LINE__, __func__,
                         "handshake requires transport_read");
        return AIRY_ENOTCONN;
    }
    n = snprintf(body, sizeof(body),
                 "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"a2a.handshake\","
                 "\"params\":{\"protocol\":\"a2a\",\"version\":\"%s\","
                 "\"endpoint\":\"%s\",\"capabilities\":%u}}",
                 A2A_V03_VERSION, endpoint ? endpoint : "", local_caps);
    if (n <= 0 || (size_t)n >= sizeof(body)) {
        airy_err_push_ex(AIRY_ERR_OVERFLOW, __FILE__, __LINE__, __func__,
                         "handshake body overflow");
        return AIRY_ERR_OVERFLOW;
    }
    rc = a2a_write_frame(adapter, body, (size_t)n);
    if (rc != AIRY_OK)
        return rc;

    if (timeout == 0u || timeout > A2A_V03_HANDSHAKE_TIMEOUT_MS)
        timeout = A2A_V03_HANDSHAKE_TIMEOUT_MS;
    rc = adapter->transport_read(adapter->transport_ctx, &resp, &resp_len, timeout);
    if (rc != AIRY_OK || !resp || resp_len == 0) {
        AIRY_LOG_WARN("a2a handshake: no response (rc=%d)", rc);
        AIRY_FREE(resp);
        airy_err_push_ex(AIRY_ENOTCONN, __FILE__, __LINE__, __func__,
                         "handshake response missing");
        return AIRY_ENOTCONN;
    }
    adapter->bytes_received += (uint64_t)resp_len;
    adapter->messages_received++;
    if (a2a_buf_contains((const char *)resp, resp_len, "\"error\"")) {
        AIRY_LOG_WARN("a2a handshake: peer returned error");
        AIRY_FREE(resp);
        airy_err_push_ex(AIRY_ENOTCONN, __FILE__, __LINE__, __func__,
                         "handshake rejected by peer");
        return AIRY_ENOTCONN;
    }
    remote_caps = a2a_parse_remote_caps((const char *)resp, resp_len);
    if (remote_caps == 0u) {
        AIRY_LOG_WARN("a2a handshake: peer advertised no capabilities");
        AIRY_FREE(resp);
        airy_err_push_ex(AIRY_ENOTCONN, __FILE__, __LINE__, __func__,
                         "capability negotiation failed");
        return AIRY_ENOTCONN;
    }
    if ((local_caps & remote_caps) == 0u) {
        AIRY_LOG_WARN("a2a handshake: no common capability (local=0x%x remote=0x%x)",
                      local_caps, remote_caps);
        AIRY_FREE(resp);
        airy_err_push_ex(AIRY_ENOTCONN, __FILE__, __LINE__, __func__,
                         "no common capability");
        return AIRY_ENOTCONN;
    }
    adapter->config.capabilities = local_caps & remote_caps;
    AIRY_FREE(resp);
    AIRY_LOG_DEBUG("a2a handshake ok: negotiated capabilities 0x%x",
                   adapter->config.capabilities);
    return AIRY_OK;
}

int a2a_adapter_init_cb(void *context)
{
    if (!context) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "a2a_adapter_init_cb: failed");
        return AIRY_ERR_UNKNOWN;
    }
    a2a_v03_config_t config = a2a_v03_config_default();
    a2a_v03_context_t *new_ctx = a2a_v03_context_create(&config);
    if (!new_ctx) {
        airy_err_push_ex(AIRY_ERR_INVALID_PARAM, __FILE__, __LINE__, __func__,
                         "a2a_v03_context_create: failed");
        return AIRY_ERR_INVALID_PARAM;
    }
    __builtin_memcpy(context, new_ctx, sizeof(struct a2a_v03_adapter_s));
    AIRY_FREE(new_ctx);
    return 0;
}
int a2a_adapter_destroy_cb(void *context)
{
    if (!context)
        return 0;
    /* Release internal heap members but never the shell: the adapter context
     * may be the static s_a2a_default_context bound at link time, and freeing
     * a non-heap address is an ASan bad-free. The holder owns the shell. */
    a2a_v03_ctx_clear((a2a_v03_context_t *)context);
    __builtin_memset(context, 0, sizeof(struct a2a_v03_adapter_s));
    return 0;
}
int a2a_adapter_encode_cb(void *c, const void *m, void **o, size_t *s)
{
    if (!c || !m || !o || !s) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "a2a_adapter_encode_cb: failed");
        return AIRY_ERR_UNKNOWN;
    }
    const char *msg = (const char *)m;
    size_t len = strlen(msg) + 1;
    char *buf = (char *)AIRY_MALLOC(len);
    if (!buf) {
        airy_err_push_ex(AIRY_ERR_OUT_OF_MEMORY, __FILE__, __LINE__, __func__,
                         "strlen: allocation failed");
        return AIRY_ERR_OUT_OF_MEMORY;
    }
    __builtin_memcpy(buf, msg, len);
    *o = buf;
    *s = len;
    return 0;
}
int a2a_adapter_decode_cb(void *c, const void *d, size_t s, void *o)
{
    if (!c || !d || !o || s == 0) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "a2a_adapter_decode_cb: failed");
        return AIRY_ERR_UNKNOWN;
    }
    __builtin_memcpy(o, d, s);
    return 0;
}
int a2a_adapter_connect_cb(void *c, const char *e)
{
    if (!c) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "a2a_adapter_connect_cb: IO error");
        return AIRY_ERR_UNKNOWN;
    }
    struct a2a_v03_adapter_s *adapter = (struct a2a_v03_adapter_s *)c;
    int rc;

    /* O-24：先完成握手/能力协商，成功才置 connected。没有双向传输即
     * 无法握手，此处 fail-closed。 */
    adapter->connected = false;
    if (!adapter->transport_write) {
        AIRY_LOG_WARN("a2a_adapter_connect_cb: no transport registered, refuse");
        airy_err_push_ex(AIRY_ENOTCONN, __FILE__, __LINE__, __func__,
                         "a2a_adapter_connect_cb: transport not set");
        return AIRY_ENOTCONN;
    }
    rc = a2a_handshake(adapter, e);
    if (rc != AIRY_OK) {
        AIRY_LOG_WARN("a2a_adapter_connect_cb: handshake failed (rc=%d)", rc);
        return rc;
    }
    adapter->connected = true;
    AIRY_LOG_DEBUG("a2a_adapter_connect_cb: connected to %s after handshake",
                   e ? e : "(unknown)");
    return 0;
}
int a2a_adapter_disconnect_cb(void *c)
{
    if (!c) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "a2a_adapter_disconnect_cb: IO error");
        return AIRY_ERR_UNKNOWN;
    }
    struct a2a_v03_adapter_s *adapter = (struct a2a_v03_adapter_s *)c;
    adapter->connected = false;
    AIRY_LOG_DEBUG("a2a_adapter_disconnect_cb: disconnected");
    return 0;
}
int a2a_adapter_is_connected_cb(void *c)
{
    if (!c)
        return 0;
    struct a2a_v03_adapter_s *adapter = (struct a2a_v03_adapter_s *)c;
    return adapter->connected ? 1 : 0;
}
int a2a_adapter_send_cb(void *c, const void *d, size_t s)
{
    if (!c || !d || s == 0) {
        airy_err_push_ex(AIRY_ERR_INVALID_PARAM, __FILE__, __LINE__, __func__,
                         "a2a_adapter_send_cb: invalid parameter");
        return AIRY_ERR_INVALID_PARAM;
    }

    struct a2a_v03_adapter_s *adapter = (struct a2a_v03_adapter_s *)c;
    if (!a2a_v03_ctx_ready(adapter, __func__, __FILE__, __LINE__))
        return AIRY_ERR_STATE_ERROR;

    if (!adapter->connected || !adapter->transport_write) {
        AIRY_LOG_WARN("send failed: not connected or no transport, connected=%d, transport_write=%p",
                 adapter->connected, (void *)(uintptr_t)adapter->transport_write);

        airy_err_push_ex(AIRY_ENOTCONN, __FILE__, __LINE__, __func__,
                         "a2a_adapter_send_cb: not connected or no transport");
        return AIRY_ENOTCONN;
    }

    /* Format A2A v03 protocol message frame:
     *   A2A/0.3\r\n
     *   Content-Length: <size>\r\n
     *   Content-Type: application/json\r\n
     *   \r\n
     *   <payload>
     */
    char header[A2A_V03_FRAME_HDR_MAX];
    int hdr_len = snprintf(header, sizeof(header),
                           A2A_V03_FRAME_MAGIC A2A_V03_FRAME_HDR_SEP
                           "Content-Length: %zu" A2A_V03_FRAME_HDR_SEP
                           "Content-Type: application/json" A2A_V03_FRAME_END,
                           s);
    if (hdr_len <= 0 || (size_t)hdr_len >= sizeof(header)) {
        airy_err_push_ex(AIRY_ERR_OVERFLOW, __FILE__, __LINE__, __func__, "header overflow");
        return AIRY_ERR_OVERFLOW;
    }

    AIRY_LOG_DEBUG("a2a_adapter_send_cb: sending %zu bytes (frame hdr=%d)", s, hdr_len);

    /* Send header */
    int rc = adapter->transport_write(adapter->transport_ctx, header, (size_t)hdr_len);
    if (rc != AIRY_OK) {
        airy_err_push_ex(AIRY_ERR_IO, __FILE__, __LINE__, __func__,
                         "transport write header failed");
        return AIRY_ERR_IO;
    }

    /* Send payload */
    rc = adapter->transport_write(adapter->transport_ctx, d, s);
    if (rc != AIRY_OK) {
        airy_err_push_ex(AIRY_ERR_IO, __FILE__, __LINE__, __func__,
                         "transport write payload failed");
        return AIRY_ERR_IO;
    }

    adapter->bytes_sent += (uint64_t)s + (uint64_t)hdr_len;
    adapter->messages_sent++;

    AIRY_LOG_DEBUG("a2a_adapter_send_cb: sent message #%llu (%zu bytes payload)",
              (unsigned long long)adapter->messages_sent, s);

    return AIRY_OK;
}
int a2a_adapter_receive_cb(void *c, void **d, size_t *s, uint32_t t)
{
    if (!c || !d || !s) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "a2a_adapter_receive_cb: failed");
        return AIRY_ERR_UNKNOWN;
    }
    *d = NULL;
    *s = 0;
    struct a2a_v03_adapter_s *adapter = (struct a2a_v03_adapter_s *)c;
    if (!a2a_v03_ctx_ready(adapter, __func__, __FILE__, __LINE__))
        return AIRY_ERR_STATE_ERROR;
    if (!adapter->transport_read) {
        airy_err_push_ex(AIRY_ERR_NOT_SUPPORTED, __FILE__, __LINE__, __func__,
                         "no read transport configured");
        return AIRY_ERR_NOT_SUPPORTED;
    }
    int rc = adapter->transport_read(adapter->transport_ctx, d, s, t);
    if (rc != AIRY_OK)
        return rc;
    if (*d && *s > 0) {
        adapter->bytes_received += (uint64_t)*s;
        adapter->messages_received++;
    }
    return AIRY_OK;
}
int a2a_adapter_handle_request_cb(void *c, const void *r, void **rp)
{
    if (!c || !r || !rp) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "a2a_adapter_handle_request_cb: failed");
        return AIRY_ERR_UNKNOWN;
    }
    a2a_v03_context_t *ctx = (a2a_v03_context_t *)c;
    const unified_message_t *msg = (const unified_message_t *)r;

    const char *method = msg->method[0] ? msg->method : "stats";
    const char *params = (const char *)(msg->payload ? msg->payload : "{}");

    char *response_json = NULL;
    int result = a2a_v03_route_request(ctx, method, params, &response_json);

    if (result == AIRY_SUCCESS && response_json) {
        *rp = response_json;
        return AIRY_SUCCESS;
    }
    AIRY_FREE(response_json);
    *rp = AIRY_STRDUP("{\"error\":\"request failed\"}");
    return result == AIRY_SUCCESS ? AIRY_ERR_UNKNOWN : result;
}
int a2a_adapter_get_version_cb(void *c, char *b, size_t s)
{
    (void)c;
    if (!b || s == 0) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "a2a_adapter_get_version_cb: failed");
        return AIRY_ERR_UNKNOWN;
    }
    snprintf(b, s, "%s", A2A_V03_VERSION);
    return 0;
}
uint32_t a2a_adapter_capabilities_cb(void *c)
{
    (void)c;
    return A2A_CAP_TASK_EXECUTION | A2A_CAP_STREAMING | A2A_CAP_NEGOTIATION;
}
int a2a_adapter_get_stats_cb(void *c, char *b, size_t s)
{
    if (!c || !b || s == 0) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "a2a_adapter_get_stats_cb: failed");
        return AIRY_ERR_UNKNOWN;
    }
    struct a2a_v03_adapter_s *a = (struct a2a_v03_adapter_s *)c;
    double avg_delegation =
        a->completed_task_count > 0 ?
            (double)a->total_delegation_ms / (double)a->completed_task_count :
            0.0;
    snprintf(b, s,
             "{\"agents\":%zu,\"tasks\":%zu,\"active\":%zu,\"completed\":%zu,"
             "\"failed\":%zu,\"avg_delegation_ms\":%.3f}",
             a->agent_count, a->task_count, a->active_task_count, a->completed_task_count,
             a->failed_task_count, avg_delegation);
    return 0;
}
