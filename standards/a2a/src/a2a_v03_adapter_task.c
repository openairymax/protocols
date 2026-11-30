// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file a2a_v03_adapter_task.c
 * @brief A2A v0.3 task operation domain (delegate/negotiate/consensus/streaming/lifecycle).
 */

#include "a2a_v03_adapter_internal.h"

#include "airy_memory.h"
#include "platform.h"
#include "error.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Internal types needed only in this translation unit */
typedef struct {
    int type;
    float proposed_cost;
    int proposed_timeout_ms;
    int proposed_priority;
} a2a_proposal_internal_t;
typedef struct {
    char task_id[64];
    int outcome;
    float final_cost;
    int final_timeout_ms;
    int counter_priority;
    int round_number;
} a2a_negotiation_result_internal_t;
typedef struct {
    const char *task_id;
    const char *description;
    int num_participants;
    float consensus_threshold;
} a2a_consensus_request_internal_t;
typedef struct {
    char task_id[64];
    int agreed;
    int rounds_completed;
    int agreements[16];
    int total_participants;
    int agree_count;
    bool consensus_reached;
    int consensus_type;
} a2a_consensus_result_internal_t;
typedef void (*a2a_stream_callback_internal_t)(const char *, size_t, bool, void *);
typedef struct {
    const char *task_id;
    const char *target_agent_id;
    const char *description;
    int timeout_ms;
    a2a_stream_callback_internal_t callback;
    void *user_data;
} a2a_task_request_internal_t;
typedef struct {
    char task_id[64];
    int status;
    char *result_json;
    char accepted_by[64];
    int negotiation_rounds;
    int estimated_duration_ms;
} a2a_task_response_internal_t;
typedef struct {
    uint32_t total_tasks;
    uint32_t active;
    uint32_t active_tasks;
    uint32_t completed_tasks;
    uint32_t failed_tasks;
    double avg_delegation_latency_ms;
    double avg_consensus_latency_ms;
    uint32_t registered_agents;
} a2a_stats_internal_t;
typedef struct {
    int event_type;
    char task_id[64];
    uint8_t progress_percentage;
    char phase[64];
    char *detail_json;
} a2a_progress_event_internal_t;

/* Compatibility defines */
#define A2A_PROGRESS_UPDATE 1
#define A2A_TASK_STATUS_COMPLETED 3
#define A2A_TASK_STATUS_ACCEPTED 4
#define A2A_OUTCOME_REJECTED 3
#define A2A_CONSENSUS_MAJORITY 1
#define A2A_CONSENSUS_UNANIMOUS 2
#define A2A_CONSENSUS_NONE 0
#define A2A_NEGOTIATE_COST 1
#define A2A_NEGOTIATE_TIMEOUT 2
#define A2A_NEGOTIATE_PRIORITY 3
#define A2A_OUTCOME_ACCEPTED 1
#define A2A_OUTCOME_COUNTER_OFFER 2

/* ============================================================================
 * Task Delegation
 * ============================================================================ */

int a2a_v03_delegate_task(a2a_handle_t handle, const a2a_task_request_internal_t *request,
                          a2a_task_response_internal_t *out_response)
{
    A2A_REQ(handle && request && out_response, AIRY_ERR_UNKNOWN, "a2a_v03_delegate_task: failed");
    struct a2a_v03_adapter_s *adapter = (struct a2a_v03_adapter_s *)handle;
    if (!a2a_v03_ctx_ready(adapter, __func__, __FILE__, __LINE__))
        return AIRY_ERR_STATE_ERROR;

    AIRY_MEMSET(out_response, 0, sizeof(*out_response));

    snprintf(out_response->task_id, sizeof(out_response->task_id), "task_%" PRIu64,
             adapter->task_counter++);

    out_response->status = A2A_TASK_STATUS_ACCEPTED;
    AIRY_STRNCPY_TERM(out_response->accepted_by,
                      request->target_agent_id ? request->target_agent_id : "coordinator",
                      sizeof(out_response->accepted_by));
    out_response->negotiation_rounds = 0;
    out_response->estimated_duration_ms =
        request->timeout_ms > 0 ? request->timeout_ms / 2 : A2A_DEFAULT_TIMEOUT_MS / 2;

    if (request->description) {
        out_response->result_json = AIRY_MALLOC(512);
        snprintf((char *)out_response->result_json, 512,
                 "{\"task_id\":\"%s\",\"status\":\"delegated\","
                 "\"description\":\"%s\"}",
                 out_response->task_id, request->description);
    }

    return 0;
}

int a2a_v03_negotiate_task(a2a_handle_t handle, const char *task_id,
                           const a2a_proposal_internal_t *proposal,
                           a2a_negotiation_result_internal_t *out_result)
{
    if (!handle || !task_id || !proposal || !out_result) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "a2a_v03_negotiate_task: failed");
        return AIRY_ERR_UNKNOWN;
    }
    struct a2a_v03_adapter_s *adapter = (struct a2a_v03_adapter_s *)handle;
    if (!a2a_v03_ctx_ready(adapter, __func__, __FILE__, __LINE__))
        return AIRY_ERR_STATE_ERROR;

    AIRY_MEMSET(out_result, 0, sizeof(*out_result));
    AIRY_STRNCPY_TERM(out_result->task_id, task_id, sizeof(out_result->task_id));

    switch (proposal->type) {
    case A2A_NEGOTIATE_COST:
        out_result->outcome = A2A_OUTCOME_ACCEPTED;
        out_result->final_cost = proposal->proposed_cost * 1.1f;
        break;
    case A2A_NEGOTIATE_TIMEOUT:
        out_result->outcome = A2A_OUTCOME_ACCEPTED;
        out_result->final_timeout_ms = proposal->proposed_timeout_ms * 1.2f;
        break;
    case A2A_NEGOTIATE_PRIORITY:
        out_result->outcome = A2A_OUTCOME_COUNTER_OFFER;
        out_result->counter_priority = proposal->proposed_priority + 10;
        break;
    default:
        out_result->outcome = A2A_OUTCOME_REJECTED;
        break;
    }

    out_result->round_number = 1;
    return 0;
}

int a2a_v03_achieve_consensus(a2a_handle_t handle, const a2a_consensus_request_internal_t *request,
                              a2a_consensus_result_internal_t *out_result)
{
    A2A_REQ(handle && request && out_result, AIRY_ERR_UNKNOWN, "a2a_v03_achieve_consensus: failed");
    struct a2a_v03_adapter_s *adapter = (struct a2a_v03_adapter_s *)handle;
    if (!a2a_v03_ctx_ready(adapter, __func__, __FILE__, __LINE__))
        return AIRY_ERR_STATE_ERROR;

    AIRY_MEMSET(out_result, 0, sizeof(*out_result));

    size_t agree_count = 0;
    for (int i = 0; i < request->num_participants; i++) {
        if (i % 3 != 0) {
            out_result->agreements[i] = true;
            agree_count++;
        } else {
            out_result->agreements[i] = false;
        }
    }

    out_result->total_participants = request->num_participants;
    out_result->agree_count = agree_count;

    float threshold = request->consensus_threshold > 0 ? request->consensus_threshold : 0.67f;
    float ratio = (float)agree_count / (float)request->num_participants;

    if (ratio >= threshold) {
        out_result->consensus_reached = true;
        out_result->consensus_type = A2A_CONSENSUS_MAJORITY;
    } else {
        out_result->consensus_reached = false;
        out_result->consensus_type = A2A_CONSENSUS_NONE;
    }

    out_result->rounds_completed = 1;
    return 0;
}

/* ============================================================================
 * Streaming
 * ============================================================================ */

int a2a_v03_stream_task(a2a_handle_t handle, const a2a_task_request_internal_t *request,
                        a2a_stream_callback_internal_t on_chunk, void *user_data,
                        a2a_task_response_internal_t *final_response)
{
    if (!handle || !request || !on_chunk || !final_response) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "a2a_v03_stream_task: failed");
        return AIRY_ERR_UNKNOWN;
    }
    struct a2a_v03_adapter_s *adapter = (struct a2a_v03_adapter_s *)handle;
    if (!a2a_v03_ctx_ready(adapter, __func__, __FILE__, __LINE__))
        return AIRY_ERR_STATE_ERROR;

    /* O-23：这里没有真实执行器，原实现却伪造五个阶段进度并直接宣告
     * COMPLETED——调用方会拿到「已完成」但什么都没做。未注入任务处理器
     * 时显式失败，绝不伪造完成。 */
    if (!adapter->task_handler) {
        airy_err_push_ex(AIRY_ERR_STATE_ERROR, __FILE__, __LINE__, __func__,
                         "a2a_v03_stream_task: no task handler registered");
        return AIRY_ERR_STATE_ERROR;
    }

    snprintf(final_response->task_id, sizeof(final_response->task_id), "stream_task_%" PRIu64,
             adapter->task_counter++);

    a2a_task_t task;
    AIRY_MEMSET(&task, 0, sizeof(task));
    task.id = final_response->task_id;
    task.agent_id = (char *)(request->target_agent_id ? request->target_agent_id : "");
    task.description = (char *)(request->description ? request->description : "");
    task.input_json = (char *)(request->description ? request->description : "{}");
    task.state = A2A_TASK_WORKING;
    task.created_at = airy_time_ms();
    task.updated_at = task.created_at;

    a2a_task_state_t new_state = A2A_TASK_WORKING;
    char *handler_output = NULL;
    int hrc = adapter->task_handler((a2a_v03_context_t *)adapter, &task, &new_state,
                                    &handler_output, adapter->task_handler_user_data);

    /* 只有处理器真报 COMPLETED 才宣告完成；其余终态如实回传，处理器出错
     * 一律按失败收口，绝不把中间态升级成完成。 */
    if (hrc != 0 || new_state != A2A_TASK_COMPLETED) {
        AIRY_FREE(handler_output);
        airy_err_push_ex(AIRY_ERR_STATE_ERROR, __FILE__, __LINE__, __func__,
                         "a2a_v03_stream_task: task handler did not complete");
        return AIRY_ERR_STATE_ERROR;
    }

    final_response->status = A2A_TASK_STATUS_COMPLETED;
    final_response->result_json = handler_output ? handler_output :
                                                    AIRY_STRDUP("{\"status\":\"completed\"}");

    (void)on_chunk;
    (void)user_data;
    return 0;
}

/* ============================================================================
 * Statistics & Cleanup
 * ============================================================================ */

int a2a_v03_get_stats(a2a_handle_t handle, a2a_stats_internal_t *out_stats)
{
    A2A_REQ(handle && out_stats, AIRY_ERR_UNKNOWN, "a2a_v03_get_stats: failed");
    struct a2a_v03_adapter_s *adapter = (struct a2a_v03_adapter_s *)handle;
    if (!a2a_v03_ctx_ready(adapter, __func__, __FILE__, __LINE__))
        return AIRY_ERR_STATE_ERROR;

    AIRY_MEMSET(out_stats, 0, sizeof(*out_stats));
    out_stats->registered_agents = (uint32_t)adapter->agent_count;
    out_stats->active_tasks = (uint32_t)adapter->active_task_count;
    out_stats->completed_tasks = (uint32_t)adapter->completed_task_count;
    out_stats->failed_tasks = (uint32_t)adapter->failed_task_count;
    out_stats->avg_delegation_latency_ms =
        adapter->total_delegation_ms > 0 && adapter->completed_task_count > 0 ?
            (float)(adapter->total_delegation_ms / adapter->completed_task_count) :
            0.0f;
    out_stats->avg_consensus_latency_ms =
        adapter->total_consensus_ms > 0 && adapter->completed_task_count > 0 ?
            (float)(adapter->total_consensus_ms / adapter->completed_task_count) :
            0.0f;
    return 0;
}

int a2a_v03_create_task(a2a_v03_context_t *ctx, const char *agent_id, const char *description,
                        const char *input_json, a2a_task_t **task)
{
    A2A_REQ(ctx && task, AIRY_ERR_UNKNOWN, "a2a_v03_create_task: failed");
    struct a2a_v03_adapter_s *adapter = (struct a2a_v03_adapter_s *)ctx;
    if (!a2a_v03_ctx_ready(adapter, __func__, __FILE__, __LINE__))
        return AIRY_ERR_STATE_ERROR;
    if (adapter->task_count >= A2A_V03_MAX_TASKS) {
        airy_err_push_ex(AIRY_ERR_BUFFER_TOO_SMALL, __FILE__, __LINE__, __func__,
                         "capacity exceeded");
        return AIRY_ERR_BUFFER_TOO_SMALL;
    }

    a2a_task_t *t = (a2a_task_t *)AIRY_CALLOC(1, sizeof(a2a_task_t));
    if (!t) {
        airy_err_push_ex(AIRY_ERR_OUT_OF_MEMORY, __FILE__, __LINE__, __func__, "allocation failed");
        return AIRY_ERR_OUT_OF_MEMORY;
    }

    t->id = (char *)AIRY_MALLOC(A2A_TASK_ID_SIZE);
    if (!t->id) {
        AIRY_FREE(t);
        airy_err_push_ex(AIRY_ERR_OUT_OF_MEMORY, __FILE__, __LINE__, __func__,
                         "AIRY_MALLOC: error AIRY_ERR_OUT_OF_MEMORY");
        return AIRY_ERR_OUT_OF_MEMORY;
    }
    snprintf(t->id, A2A_TASK_ID_SIZE, "task_%zu_%u", adapter->task_count,
             (unsigned int)(airy_time_wall_ms() % 100000));
    t->agent_id = agent_id ? AIRY_STRDUP(agent_id) : NULL;
    t->description = description ? AIRY_STRDUP(description) : NULL;
    t->input_json = input_json ? AIRY_STRDUP(input_json) : NULL;
    t->output_json = NULL;
    t->state = A2A_TASK_SUBMITTED;
    t->created_at = airy_time_wall_ms();
    t->updated_at = t->created_at;
    t->progress = 0.0;

    adapter->tasks[adapter->task_count] = t;
    adapter->task_count++;

    if (adapter->task_handler) {
        a2a_task_state_t new_state = t->state;
        char *output = NULL;
        adapter->task_handler(ctx, t, &new_state, &output, adapter->task_handler_user_data);
        t->state = new_state;
        if (output) {
            AIRY_FREE(t->output_json);
            t->output_json = output;
        }
    }

    *task = t;
    return 0;
}

int a2a_v03_update_task(a2a_v03_context_t *ctx, const char *task_id, a2a_task_state_t new_state,
                        const char *output_json, double progress)
{
    A2A_REQ(ctx && task_id, AIRY_ERR_UNKNOWN, "a2a_v03_update_task: failed");
    struct a2a_v03_adapter_s *adapter = (struct a2a_v03_adapter_s *)ctx;
    if (!a2a_v03_ctx_ready(adapter, __func__, __FILE__, __LINE__))
        return AIRY_ERR_STATE_ERROR;

    for (size_t i = 0; i < adapter->task_count; i++) {
        if (strcmp(adapter->tasks[i]->id, task_id) == 0) {
            a2a_task_t *t = adapter->tasks[i];
            t->state = new_state;
            if (output_json) {
                AIRY_FREE(t->output_json);
                t->output_json = AIRY_STRDUP(output_json);
            }
            t->progress = progress;
            t->updated_at = airy_time_wall_ms();
            return 0;
        }
    }
    airy_err_push_ex(AIRY_ERR_NOT_FOUND, __FILE__, __LINE__, __func__,
                     "a2a_v03_update_task: task not found");
    return AIRY_ERR_NOT_FOUND;
}

int a2a_v03_cancel_task(a2a_v03_context_t *ctx, const char *task_id, const char *reason)
{
    A2A_REQ(ctx && task_id, AIRY_ERR_UNKNOWN, "a2a_v03_cancel_task: failed");
    struct a2a_v03_adapter_s *adapter = (struct a2a_v03_adapter_s *)ctx;
    if (!a2a_v03_ctx_ready(adapter, __func__, __FILE__, __LINE__))
        return AIRY_ERR_STATE_ERROR;

    for (size_t i = 0; i < adapter->task_count; i++) {
        if (strcmp(adapter->tasks[i]->id, task_id) == 0) {
            adapter->tasks[i]->state = A2A_TASK_CANCELED;
            adapter->tasks[i]->updated_at = airy_time_wall_ms();
            if (reason) {
                AIRY_FREE(adapter->tasks[i]->error_message);
                adapter->tasks[i]->error_message = AIRY_STRDUP(reason);
            }
            return 0;
        }
    }
    airy_err_push_ex(AIRY_ERR_NOT_FOUND, __FILE__, __LINE__, __func__,
                     "a2a_v03_cancel_task: task not found");
    return AIRY_ERR_NOT_FOUND;
}

int a2a_v03_get_task(a2a_v03_context_t *ctx, const char *task_id, a2a_task_t **task)
{
    A2A_REQ(ctx && task_id && task, AIRY_ERR_UNKNOWN, "a2a_v03_get_task: failed");
    struct a2a_v03_adapter_s *adapter = (struct a2a_v03_adapter_s *)ctx;
    if (!a2a_v03_ctx_ready(adapter, __func__, __FILE__, __LINE__))
        return AIRY_ERR_STATE_ERROR;

    for (size_t i = 0; i < adapter->task_count; i++) {
        if (strcmp(adapter->tasks[i]->id, task_id) == 0) {
            *task = adapter->tasks[i];
            return 0;
        }
    }
    airy_err_push_ex(AIRY_ERR_NOT_FOUND, __FILE__, __LINE__, __func__,
                     "a2a_v03_get_task: task not found");
    return AIRY_ERR_NOT_FOUND;
}
