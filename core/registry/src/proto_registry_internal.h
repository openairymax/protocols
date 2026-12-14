// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

// @owner: team-B
/**
 * @file proto_registry_internal.h
 * @brief Protocol Registry 内部共享声明：注册表结构定义
 *
 * 自 protocol_registry.c 拆出（0.1.21 G24），公共头与 ABI 不变。
 */

#ifndef AIRY_RT_PROTO_REGISTRY_INTERNAL_H
#define AIRY_RT_PROTO_REGISTRY_INTERNAL_H

#include "protocol_registry.h"

#include <stdbool.h>

struct protocol_registry_s {
    proto_registry_entry_t entries[PROTO_REGISTRY_MAX_ADAPTERS];
    size_t entry_count;
    proto_registry_event_fn event_callback;
    void *event_callback_data;
    bool initialized;
};

#endif /* AIRY_RT_PROTO_REGISTRY_INTERNAL_H */
