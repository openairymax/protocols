// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

// @owner: team-B
/**
 * @file protocol_registry_query.c
 * @brief Protocol Registry 查询与报告域：检索、筛选、统计、健康与 JSON 导出
 *
 * 自 protocol_registry.c 拆出（0.1.21 G24），共享声明见
 * proto_registry_internal.h。
 */

#define LOG_TAG "protocol_registry"

#include "proto_registry_internal.h"

#include "airy_memory.h"
#include "error.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

proto_registry_entry_t *proto_registry_find(protocol_registry_t *registry, const char *name)
{
    if (!registry || !name)
        return NULL;

    for (size_t i = 0; i < registry->entry_count; i++) {
        if (strncmp(registry->entries[i].name, name, PROTO_REGISTRY_NAME_MAX_LEN - 1) == 0)
            return &registry->entries[i];
    }
    return NULL;
}

proto_registry_entry_t *proto_registry_find_by_type(protocol_registry_t *registry,
                                                    proto_type_t type)
{
    if (!registry)
        return NULL;

    for (size_t i = 0; i < registry->entry_count; i++) {
        if (registry->entries[i].type == type &&
            (registry->entries[i].state == PROTO_STATE_ACTIVE ||
             registry->entries[i].state == PROTO_STATE_READY))
            return &registry->entries[i];
    }
    return NULL;
}

proto_registry_entry_t *proto_registry_find_by_capability(protocol_registry_t *registry,
                                                          uint32_t required_caps)
{
    if (!registry)
        return NULL;

    for (size_t i = 0; i < registry->entry_count; i++) {
        if ((registry->entries[i].capabilities & required_caps) == required_caps &&
            (registry->entries[i].state == PROTO_STATE_ACTIVE ||
             registry->entries[i].state == PROTO_STATE_READY))
            return &registry->entries[i];
    }
    return NULL;
}

size_t proto_registry_list_all(protocol_registry_t *registry, proto_registry_entry_t **entries)
{
    if (!registry || !entries)
        return 0;

    *entries = (proto_registry_entry_t *)AIRY_CALLOC(registry->entry_count,
                                                     sizeof(proto_registry_entry_t));
    if (!*entries && registry->entry_count > 0)
        return 0;

    __builtin_memcpy(*entries, registry->entries,
                     registry->entry_count * sizeof(proto_registry_entry_t));
    return registry->entry_count;
}

typedef bool (*proto_match_fn)(const proto_registry_entry_t *entry, const void *arg);

static bool match_category(const proto_registry_entry_t *entry, const void *arg)
{
    return entry->category == *(const proto_category_t *)arg;
}

static bool match_active(const proto_registry_entry_t *entry, const void *arg)
{
    (void)arg;
    return entry->state == PROTO_STATE_ACTIVE || entry->state == PROTO_STATE_READY;
}

/**
 * @brief 条目筛选管道单源：计数 -> 分配 -> 复制，两遍扫描语义。
 * @param match 谓词；arg 谓词参数（值谓词传指针，无参谓词传 NULL）
 * @return 命中数；无命中时 *entries 置 NULL；分配失败返回 0
 */
static size_t registry_select(protocol_registry_t *registry, proto_registry_entry_t **entries,
                              proto_match_fn match, const void *arg)
{
    if (!registry || !entries)
        return 0;

    size_t count = 0;
    for (size_t i = 0; i < registry->entry_count; i++) {
        if (match(&registry->entries[i], arg))
            count++;
    }

    if (count == 0) {
        *entries = NULL;
        return 0;
    }

    *entries = (proto_registry_entry_t *)AIRY_CALLOC(count, sizeof(proto_registry_entry_t));
    if (!*entries)
        return 0;

    size_t idx = 0;
    for (size_t i = 0; i < registry->entry_count && idx < count; i++) {
        if (match(&registry->entries[i], arg))
            (*entries)[idx++] = registry->entries[i];
    }
    return idx;
}

size_t proto_registry_list_by_category(protocol_registry_t *registry, proto_category_t category,
                                       proto_registry_entry_t **entries)
{
    return registry_select(registry, entries, match_category, &category);
}

size_t proto_registry_list_active(protocol_registry_t *registry, proto_registry_entry_t **entries)
{
    return registry_select(registry, entries, match_active, NULL);
}

int proto_registry_get_statistics(protocol_registry_t *registry, proto_registry_stats_t *stats)
{
    AIRY_CHECK(registry != NULL, AIRY_ERR_NULL_POINTER, "registry is NULL");
    AIRY_CHECK(stats != NULL, AIRY_ERR_NULL_POINTER, "stats is NULL");

    AIRY_MEMSET(stats, 0, sizeof(proto_registry_stats_t));

    stats->total_entries = registry->entry_count;
    stats->total_uptime_sec = 0.0;

    for (size_t i = 0; i < registry->entry_count; i++) {
        const proto_registry_entry_t *e = &registry->entries[i];
        if (e->state == PROTO_STATE_ACTIVE || e->state == PROTO_STATE_READY)
            stats->active_entries++;
        if (e->is_builtin)
            stats->builtin_entries++;
        else
            stats->custom_entries++;
        stats->total_requests += e->request_count;
        stats->total_errors += e->error_count;
        if (e->activated_at > 0) {
            double uptime = difftime(time(NULL), (time_t)e->activated_at);
            if (uptime > stats->total_uptime_sec)
                stats->total_uptime_sec = uptime;
        }
        stats->avg_system_latency_ms += e->avg_latency_ms;
    }

    if (stats->active_entries > 0)
        stats->avg_system_latency_ms /= (double)stats->active_entries;

    return 0;
}

int proto_registry_health_check(protocol_registry_t *registry, size_t *healthy, size_t *degraded)
{
    size_t ok = 0;
    size_t bad = 0;

    AIRY_CHECK(registry != NULL, AIRY_ERR_NULL_POINTER, "registry is NULL");

    for (size_t i = 0; i < registry->entry_count; i++) {
        proto_registry_entry_t *entry = &registry->entries[i];
        bool connected = true;

        /* O-50：is_connected 槽真实参与健康判定，不再零消费者空置。 */
        if (entry->adapter && entry->adapter->is_connected) {
            void *ctx = entry->context ? entry->context : entry->adapter->context;
            connected = entry->adapter->is_connected(ctx) > 0;
        }

        if (entry->state == PROTO_STATE_ACTIVE || entry->state == PROTO_STATE_READY) {
            if (!connected) {
                proto_registry_set_state(registry, entry->name, PROTO_STATE_DEGRADED);
                bad++;
            } else {
                ok++;
            }
        } else if (entry->state == PROTO_STATE_DEGRADED) {
            if (connected) {
                proto_registry_set_state(registry, entry->name, PROTO_STATE_ACTIVE);
                ok++;
            } else {
                bad++;
            }
        }
    }

    if (healthy)
        *healthy = ok;
    if (degraded)
        *degraded = bad;

    return 0;
}

int proto_registry_export_json(protocol_registry_t *registry, char *json_buffer, size_t buffer_size)
{
    AIRY_CHECK(registry != NULL, AIRY_ERR_NULL_POINTER, "registry is NULL");
    AIRY_CHECK(json_buffer != NULL, AIRY_ERR_NULL_POINTER, "json_buffer is NULL");
    AIRY_CHECK(buffer_size >= 128, AIRY_ERR_BUFFER_TOO_SMALL, "buffer_size too small");

    int pos = 0;
    /* snprintf 截断时返回「应有长度」：不逐次钳制的话 pos 可越过
     * buffer_size，下一次 buffer_size - pos 下溢成巨值，构成越界写。
     * 每次追加后立刻校验，越界即截断返回。 */
#define PROTO_JSON_APPEND_OK(p, sz) ((p) >= 0 && (size_t)(p) < (sz))
    pos += snprintf(json_buffer + pos, buffer_size - pos,
                    "{\"registry_version\":\"%s\",\"total\":%zu,\"entries\":[",
                    PROTO_REGISTRY_VERSION, registry->entry_count);
    if (!PROTO_JSON_APPEND_OK(pos, buffer_size))
        return -2;

    for (size_t i = 0; i < registry->entry_count && (size_t)pos < buffer_size - 200; i++) {
        const proto_registry_entry_t *e = &registry->entries[i];
        if (i > 0) {
            pos += snprintf(json_buffer + pos, buffer_size - pos, ",");
            if (!PROTO_JSON_APPEND_OK(pos, buffer_size))
                return -2;
        }
        pos += snprintf(json_buffer + pos, buffer_size - pos,
                        "{\"name\":\"%s\",\"ver\":\"%s\",\"cat\":\"%s\","
                        "\"type\":%d,\"caps\":0x%08x,\"state\":\"%s\","
                        "\"reqs\":%llu,\"errs\":%llu,\"latency\":%.2f}",
                        e->name, e->version, proto_category_to_string(e->category), (int)e->type,
                        e->capabilities, proto_state_to_string(e->state),
                        (unsigned long long)e->request_count, (unsigned long long)e->error_count,
                        e->avg_latency_ms);
        if (!PROTO_JSON_APPEND_OK(pos, buffer_size))
            return -2;
    }
#undef PROTO_JSON_APPEND_OK

    pos += snprintf(json_buffer + pos, buffer_size - pos, "]}");

    return (pos >= 0 && (size_t)pos < buffer_size) ? 0 : -2;
}
