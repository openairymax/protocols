// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file a2a_v03_adapter_task.c
 * @brief A2A v0.3 task operation domain (consensus/lifecycle/stats).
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

/* ============================================================================
 * Task accounting
 * ============================================================================ */

/* 活跃态判定：仅这三个态计为在途，其余均为终态。 */
static bool a2a_task_live(a2a_task_state_t st)
{
    return st == A2A_TASK_SUBMITTED || st == A2A_TASK_WORKING || st == A2A_TASK_INPUT_REQUIRED;
}

/* 入账：新任务或在途/终态的首次归集。终态一次性累计端到端委派时延。 */
static void a2a_stats_admit(struct a2a_v03_adapter_s *a, a2a_task_state_t st, uint64_t ms)
{
    if (a2a_task_live(st)) {
        a->active_task_count++;
        return;
    }
    if (st == A2A_TASK_COMPLETED)
        a->completed_task_count++;
    else
        a->failed_task_count++; /* FAILED / CANCELED / REJECTED 均非成功完成 */
    a->total_delegation_ms += ms;
}

/* 迁移：仅允许离开活跃态，终态不可再迁移，避免重复归集。同态迁移幂等。 */
static void a2a_stats_move(struct a2a_v03_adapter_s *a, a2a_task_state_t old_st,
                           a2a_task_state_t new_st, uint64_t ms)
{
    if (old_st == new_st || !a2a_task_live(old_st))
        return;
    if (a->active_task_count > 0)
        a->active_task_count--;
    a2a_stats_admit(a, new_st, ms);
}

/* ============================================================================
 * Consensus
 * ============================================================================ */

int a2a_v03_achieve_consensus(a2a_handle_t handle, const a2a_consensus_request_internal_t *request,
                              a2a_consensus_result_internal_t *out_result)
{
    A2A_REQ(handle && request && out_result, AIRY_ERR_UNKNOWN, "a2a_v03_achieve_consensus: failed");
    struct a2a_v03_adapter_s *adapter = (struct a2a_v03_adapter_s *)handle;
    if (!a2a_v03_ctx_ready(adapter, __func__, __FILE__, __LINE__))
        return AIRY_ERR_STATE_ERROR;

    AIRY_MEMSET(out_result, 0, sizeof(*out_result));

    /* O-23：本函数没有任何真实投票来源——原实现用 i % 3 生成 agreements[]
     * 并据此宣告共识，纯属伪造。v0.3 适配器不采集参与者投票，因此在
     * 拿到真实投票/协商结果之前显式失败，绝不输出编造的共识结论。 */
    (void)adapter;
    airy_err_push_ex(AIRY_ERR_NOT_IMPLEMENTED, __FILE__, __LINE__, __func__,
                     "a2a_v03_achieve_consensus: no vote source; consensus not computed");
    return AIRY_ERR_NOT_IMPLEMENTED;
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
        adapter->completed_task_count > 0 ?
            (float)adapter->total_delegation_ms / (float)adapter->completed_task_count :
            0.0f;
    out_stats->avg_consensus_latency_ms =
        adapter->completed_task_count > 0 ?
            (float)adapter->total_consensus_ms / (float)adapter->completed_task_count :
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
    /* 两种合法角色：注册了 task_handler 即为内联执行器，创建后立即执行并
     * 以处理器结果落状态；未注册即任务 broker——只登记 SUBMITTED 记录，
     * 由调用方经 update_task/cancel_task 推进（a2a_d 服务即此模式）。
     * 两种情况都不允许“处理器失败却留下已受理任务”。 */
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

    if (adapter->task_handler) {
        a2a_task_state_t new_state = t->state;
        char *output = NULL;
        int hrc =
            adapter->task_handler(ctx, t, &new_state, &output, adapter->task_handler_user_data);
        t->state = new_state;
        t->updated_at = airy_time_wall_ms();
        if (output) {
            AIRY_FREE(t->output_json);
            t->output_json = output;
        }
        /* 处理器失败不得留下「已受理」的幻影任务：回收对象并以错误码回传。 */
        if (hrc != 0) {
            a2a_task_destroy(t);
            airy_err_push_ex(AIRY_ERR_EXEC_FAIL, __FILE__, __LINE__, __func__,
                             "a2a_v03_create_task: task handler failed");
            return AIRY_ERR_EXEC_FAIL;
        }
    }

    adapter->tasks[adapter->task_count] = t;
    adapter->task_count++;
    a2a_stats_admit(adapter, t->state, t->updated_at - t->created_at);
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
            a2a_task_state_t old_state = t->state;
            t->state = new_state;
            if (output_json) {
                AIRY_FREE(t->output_json);
                t->output_json = AIRY_STRDUP(output_json);
            }
            t->progress = progress;
            t->updated_at = airy_time_wall_ms();
            a2a_stats_move(adapter, old_state, new_state, t->updated_at - t->created_at);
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
            a2a_task_t *t = adapter->tasks[i];
            a2a_task_state_t old_state = t->state;
            t->state = A2A_TASK_CANCELED;
            t->updated_at = airy_time_wall_ms();
            if (reason) {
                AIRY_FREE(t->error_message);
                t->error_message = AIRY_STRDUP(reason);
            }
            a2a_stats_move(adapter, old_state, A2A_TASK_CANCELED,
                           t->updated_at - t->created_at);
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
