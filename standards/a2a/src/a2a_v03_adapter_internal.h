// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file a2a_v03_adapter_internal.h
 * @brief Internal types and cross-file declarations shared by the A2A v0.3 adapter split files.
 */

#ifndef A2A_V03_ADAPTER_INTERNAL_H
#define A2A_V03_ADAPTER_INTERNAL_H

#include "a2a_v03_adapter.h"
#include "error.h"

/* Forward declarations for types defined in header */
typedef struct a2a_v03_adapter_s a2a_v03_adapter_t;

/* Internal agent card struct with fixed arrays (used internally by this file) */
typedef struct {
    char id[64];
    char name[128];
    char url[512];
    char capabilities[1024];
    int version;
    int protocol_version;
    bool available;
    char *capabilities_json;
    a2a_capability_t capabilities_mask;
} a2a_internal_card_t;

/* Transport write callback type for sending data through the transport layer */
typedef int (*a2a_transport_write_fn)(void *transport_ctx, const void *data, size_t size);

/* Transport read callback type: reads one message from the transport.
 * On success returns 0 and sets *data (heap-allocated, caller frees) and *size. */
typedef int (*a2a_transport_read_fn)(void *transport_ctx, void **data, size_t *size,
                                     uint32_t timeout_ms);

/* Use header-declared types; define local adapter state */
struct a2a_v03_adapter_s {
    a2a_internal_card_t agents[A2A_V03_MAX_AGENTS];
    size_t agent_count;
    uint64_t task_counter;
    size_t active_task_count;
    size_t completed_task_count;
    size_t failed_task_count;
    uint64_t total_delegation_ms;
    uint64_t total_consensus_ms;
    bool initialized;
    a2a_v03_config_t config;
    a2a_task_t *tasks[A2A_V03_MAX_TASKS];
    size_t task_count;
    a2a_notification_handler_t notification_handler;
    void *notification_handler_user_data;
    a2a_task_handler_t task_handler;
    void *task_handler_user_data;
    a2a_message_handler_t message_handler;
    void *message_handler_user_data;
    a2a_negotiation_handler_t negotiation_handler;
    void *negotiation_handler_user_data;
    a2a_streaming_handler_t streaming_handler;
    void *streaming_handler_user_data;
    /* Transport layer for sending data */
    a2a_transport_write_fn transport_write;
    /* Optional transport layer for receiving data (may be NULL) */
    a2a_transport_read_fn transport_read;
    void *transport_ctx;
    bool connected;
    uint64_t bytes_sent;
    uint64_t messages_sent;
    uint64_t bytes_received;
    uint64_t messages_received;
};

/* 任务生命周期统计快照（SSoT）：计数与累计时延只在 task 域维护、只经本
 * 接口取出。适配器 get_stats 回调与 route 的 count/stats 动作键名各自遵循
 * 既有契约，但数值不得自行复算——两处都从这里取，避免分母口径分叉。 */
typedef struct {
    size_t agents;
    size_t tasks;
    size_t active;
    size_t completed;
    size_t failed;
    uint64_t delegation_ms;
    uint64_t consensus_ms;
} a2a_metrics_t;

void a2a_v03_metrics(a2a_v03_context_t *ctx, a2a_metrics_t *out);

/* 平均时长：分母为全部终态任务（完成 + 失败），与累计时延的入账口径一致。
 * 只按完成数作分母会把失败任务的时延摊到成功样本上，得到偏大的均值。 */
static inline double a2a_metrics_avg_ms(uint64_t sum, const a2a_metrics_t *m)
{
    size_t done = m->completed + m->failed;
    return done > 0 ? (double)sum / (double)done : 0.0;
}

/* Readiness mechanism (SSoT): every domain entry point funnels its
 * "adapter must be initialized" guard through here, so the error code, the
 * message text and the push site stay single-sourced. Callers forward their
 * own __func__/__FILE__/__LINE__ to keep the pushed error pointing at the real
 * call site; a NULL context is treated as not ready. Returns true when the
 * adapter may proceed. */
static inline bool a2a_v03_ctx_ready(const a2a_v03_adapter_t *a2a, const char *fn,
                                     const char *file, int line)
{
    if (a2a && a2a->initialized)
        return true;
    airy_err_push_ex(AIRY_ERR_STATE_ERROR, file, line, fn, "not initialized");
    return false;
}

/* Reset a context in place: release every owned heap member (agents, tasks,
 * the static agent card) but keep the shell struct itself. Callers that own
 * the shell may free it afterwards; callers bound to a static shell must not. */
void a2a_v03_ctx_clear(a2a_v03_context_t *ctx);

/* 参数门禁：条件不成立即在调用点上报同一错误码并返回 */
#define A2A_REQ(cond, code, msg)                                                     \
    do {                                                                             \
        if (!(cond)) {                                                               \
            airy_err_push_ex(code, __FILE__, __LINE__, __func__, msg);               \
            return code;                                                             \
        }                                                                            \
    } while (0)

/* Compatibility defines shared across split files */
#define A2A_VERSION "0.3"

/* Protocol adapter callbacks (was static; referenced by a2a_v03_get_adapter()) **/
int a2a_adapter_init_cb(void *context);
int a2a_adapter_destroy_cb(void *context);
int a2a_adapter_encode_cb(void *c, const void *m, void **o, size_t *s);
int a2a_adapter_decode_cb(void *c, const void *d, size_t s, void *o);
int a2a_adapter_connect_cb(void *c, const char *e);
int a2a_adapter_disconnect_cb(void *c);
int a2a_adapter_is_connected_cb(void *c);
int a2a_adapter_send_cb(void *c, const void *d, size_t s);
int a2a_adapter_receive_cb(void *c, void **d, size_t *s, uint32_t t);
int a2a_adapter_handle_request_cb(void *c, const void *r, void **rp);
int a2a_adapter_get_version_cb(void *c, char *b, size_t s);
uint32_t a2a_adapter_capabilities_cb(void *c);
int a2a_adapter_get_stats_cb(void *c, char *b, size_t s);

/* A2A v0.3 认证加密原语（a2a_v03_crypto.c），供 auth 域复用。 */
void a2a_hex_encode(const uint8_t *data, size_t len, char *out, size_t out_size);
void a2a_hmac_sha256(const void *key, size_t key_len, const void *msg, size_t msg_len, uint8_t *out);
int a2a_const_time_eq(const uint8_t *a, const uint8_t *b, size_t len);
uint32_t a2a_simple_hash(const char *data, size_t len);

#endif /* A2A_V03_ADAPTER_INTERNAL_H */
