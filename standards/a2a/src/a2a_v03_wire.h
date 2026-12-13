// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file a2a_v03_wire.h
 * @brief A2A v0.3 结果形态投影（对象 → cJSON）的内部契约。
 *
 * 与路由表分离：路由随「支持哪些方法」变化，本域随「一个对象在网络
 * 上长什么样」变化。字段增删只动本域，方法增删只动路由，两者的评审
 * 关注点不同，合在一处会让任一变更都要求通读另一侧。
 */

#ifndef A2A_V03_WIRE_H
#define A2A_V03_WIRE_H

#include "a2a_v03_adapter.h"

#include <cjson/cJSON.h>
#include <stddef.h>

void a2a_wire_str(cJSON *obj, const char *key, const char *val);
cJSON *a2a_wire_card(const a2a_agent_card_t *card);
cJSON *a2a_wire_task(const a2a_task_t *task);
cJSON *a2a_wire_msg(const a2a_message_t *msg);
int a2a_wire_out(cJSON *obj, char **response_json);
int a2a_wire_obj(cJSON *obj, const char *key, char **response_json);
void a2a_wire_free(a2a_agent_card_t **results, size_t count);

#endif /* A2A_V03_WIRE_H */
