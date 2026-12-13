// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file a2a_v03_wire.c
 * @brief A2A v0.3 结果形态投影实现（对象 → cJSON → JSON 文本）。
 *
 * 自 a2a_v03_adapter_route.c 拆出（G24 单文件体量）。产物必须与 a2a_d
 * 服务层当年自建的负载逐字段一致，故字段名不在此处「顺手优化」，只在
 * 协议契约变更时改动。
 */

#include "a2a_v03_wire.h"

#include "airy_memory.h"
#include "error.h"

void a2a_wire_str(cJSON *obj, const char *key, const char *val)
{
    if (val)
        cJSON_AddStringToObject(obj, key, val);
    else
        cJSON_AddNullToObject(obj, key);
}

cJSON *a2a_wire_card(const a2a_agent_card_t *card)
{
    if (!card)
        return NULL;

    cJSON *obj = cJSON_CreateObject();
    if (!obj)
        return NULL;

    a2a_wire_str(obj, "id", card->id);
    a2a_wire_str(obj, "name", card->name);
    a2a_wire_str(obj, "description", card->description);
    a2a_wire_str(obj, "url", card->url);
    a2a_wire_str(obj, "version", card->version);
    cJSON_AddNumberToObject(obj, "protocol_version", (double)card->protocol_version);
    cJSON_AddNumberToObject(obj, "capabilities", (double)(int)card->capabilities);
    cJSON_AddBoolToObject(obj, "available", card->available);

    return obj;
}

cJSON *a2a_wire_task(const a2a_task_t *task)
{
    if (!task)
        return NULL;

    cJSON *obj = cJSON_CreateObject();
    if (!obj)
        return NULL;

    a2a_wire_str(obj, "id", task->id);
    a2a_wire_str(obj, "session_id", task->session_id);
    a2a_wire_str(obj, "agent_id", task->agent_id);
    cJSON_AddNumberToObject(obj, "state", (double)task->state);
    a2a_wire_str(obj, "description", task->description);
    a2a_wire_str(obj, "input_json", task->input_json);
    a2a_wire_str(obj, "output_json", task->output_json);
    cJSON_AddNumberToObject(obj, "progress", task->progress);
    cJSON_AddNumberToObject(obj, "created_at", (double)task->created_at);
    cJSON_AddNumberToObject(obj, "updated_at", (double)task->updated_at);
    a2a_wire_str(obj, "error_message", task->error_message);

    return obj;
}

cJSON *a2a_wire_msg(const a2a_message_t *msg)
{
    if (!msg)
        return NULL;

    cJSON *obj = cJSON_CreateObject();
    if (!obj)
        return NULL;

    a2a_wire_str(obj, "role", msg->role);
    cJSON_AddNumberToObject(obj, "type", (double)msg->type);
    a2a_wire_str(obj, "content_json", msg->content_json);
    a2a_wire_str(obj, "mime_type", msg->mime_type);

    return obj;
}

int a2a_wire_out(cJSON *obj, char **response_json)
{
    char *str = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);
    if (!str)
        return AIRY_ERR_OUT_OF_MEMORY;

    *response_json = AIRY_STRDUP(str);
    AIRY_FREE(str);
    return *response_json ? AIRY_SUCCESS : AIRY_ERR_OUT_OF_MEMORY;
}

int a2a_wire_obj(cJSON *obj, const char *key, char **response_json)
{
    if (!obj)
        return AIRY_ERR_OUT_OF_MEMORY;

    cJSON *result = cJSON_CreateObject();
    if (!result) {
        cJSON_Delete(obj);
        return AIRY_ERR_OUT_OF_MEMORY;
    }

    cJSON_AddItemToObject(result, key, obj);
    return a2a_wire_out(result, response_json);
}

void a2a_wire_free(a2a_agent_card_t **results, size_t count)
{
    if (!results)
        return;
    for (size_t i = 0; i < count; i++) {
        if (results[i]) {
            a2a_agent_card_destroy(results[i]);
            AIRY_FREE(results[i]);
        }
    }
    AIRY_FREE(results);
}
