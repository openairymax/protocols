// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

// @owner: team-B
/**
 * @file protocol_registry.c
 * @brief Protocol Registry Center Implementation
 */

#define LOG_TAG "protocol_registry"

#include "protocol_registry.h"
#include "proto_registry_internal.h"

#include "error.h"
#include "airy_memory.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static protocol_registry_t *g_registry = NULL;

const char *proto_category_to_string(proto_category_t cat)
{
    static const char *names[] = {"core", "standard", "integration", "framework", "custom"};
    if (cat >= 0 && cat < PROTO_CATEGORY_COUNT)
        return names[cat];
    return "unknown";
}

const char *proto_state_to_string(proto_state_t state)
{
    static const char *names[] = {"unregistered", "registered", "initializing", "ready",
                                  "active",       "degraded",   "error",        "shutdown"};
    if (state >= 0 && state <= PROTO_STATE_SHUTDOWN)
        return names[state];
    return "unknown";
}

protocol_registry_t *proto_registry_create(void)
{
    protocol_registry_t *registry =
        (protocol_registry_t *)AIRY_CALLOC(1, sizeof(protocol_registry_t));
    if (!registry)
        return NULL;

    registry->entry_count = 0;
    registry->event_callback = NULL;
    registry->event_callback_data = NULL;
    registry->initialized = true;

    return registry;
}

protocol_registry_t *proto_registry_get(void)
{
    if (!g_registry)
        g_registry = proto_registry_create();
    return g_registry;
}

void proto_registry_destroy(protocol_registry_t *registry)
{
    if (!registry)
        return;

    for (size_t i = 0; i < registry->entry_count; i++) {
        AIRY_MEMSET(&registry->entries[i], 0, sizeof(proto_registry_entry_t));
    }
    registry->entry_count = 0;

    if (registry == g_registry)
        g_registry = NULL;

    AIRY_FREE(registry);
}

const char *proto_registry_version(void)
{
    return PROTO_REGISTRY_VERSION;
}

int proto_registry_register(protocol_registry_t *registry, const char *name, const char *version,
                            const char *description, proto_category_t category, proto_type_t type,
                            uint32_t capabilities, const protocol_adapter_t *adapter, void *context)
{
    AIRY_CHECK(registry != NULL, AIRY_ERR_NULL_POINTER, "registry is NULL");
    AIRY_CHECK(name != NULL, AIRY_ERR_NULL_POINTER, "name is NULL");
    if (registry->entry_count >= PROTO_REGISTRY_MAX_ADAPTERS)
        return AIRY_ERR_OVERFLOW;

    for (size_t i = 0; i < registry->entry_count; i++) {
        if (strncmp(registry->entries[i].name, name, PROTO_REGISTRY_NAME_MAX_LEN - 1) == 0)
            return AIRY_ERR_NULL_POINTER;
    }

    proto_registry_entry_t *entry = &registry->entries[registry->entry_count];
    AIRY_MEMSET(entry, 0, sizeof(proto_registry_entry_t));

    snprintf(entry->name, PROTO_REGISTRY_NAME_MAX_LEN, "%s", name);
    snprintf(entry->version, sizeof(entry->version), "%s", version ? version : "1.0.0");
    if (description)
        snprintf(entry->description, PROTO_REGISTRY_DESC_MAX_LEN, "%s", description);
    entry->category = category;
    entry->type = type;
    entry->capabilities = capabilities;
    entry->state = PROTO_STATE_REGISTERED;
    entry->adapter = adapter;
    entry->context = context;
    entry->dependency_count = 0;
    entry->registered_at = (uint64_t)(time(NULL));
    entry->request_count = 0;
    entry->error_count = 0;
    entry->avg_latency_ms = 0.0;
    entry->is_builtin = false;

    registry->entry_count++;

    if (registry->event_callback) {
        registry->event_callback("register", name, PROTO_STATE_UNREGISTERED, PROTO_STATE_REGISTERED,
                                 registry->event_callback_data);
    }

    return 0;
}

int proto_registry_unregister(protocol_registry_t *registry, const char *name)
{
    AIRY_CHECK(registry != NULL, AIRY_ERR_NULL_POINTER, "registry is NULL");
    AIRY_CHECK(name != NULL, AIRY_ERR_NULL_POINTER, "name is NULL");

    for (size_t i = 0; i < registry->entry_count; i++) {
        if (strncmp(registry->entries[i].name, name, PROTO_REGISTRY_NAME_MAX_LEN - 1) == 0) {
            proto_state_t old_state = registry->entries[i].state;

            if (i < registry->entry_count - 1) {
                __builtin_memmove(&registry->entries[i], &registry->entries[i + 1],
                                  (registry->entry_count - i - 1) * sizeof(proto_registry_entry_t));
            }
            registry->entry_count--;

            if (registry->event_callback) {
                registry->event_callback("unregister", name, old_state, PROTO_STATE_UNREGISTERED,
                                         registry->event_callback_data);
            }

            return 0;
        }
    }
    return AIRY_ERR_OUT_OF_MEMORY;
}

int proto_registry_set_state(protocol_registry_t *registry, const char *name, proto_state_t state)
{
    AIRY_CHECK(registry != NULL, AIRY_ERR_NULL_POINTER, "registry is NULL");
    AIRY_CHECK(name != NULL, AIRY_ERR_NULL_POINTER, "name is NULL");

    proto_registry_entry_t *entry = proto_registry_find(registry, name);
    if (!entry)
        return AIRY_ERR_OUT_OF_MEMORY;

    proto_state_t old_state = entry->state;
    entry->state = state;

    if (state == PROTO_STATE_ACTIVE)
        entry->activated_at = (uint64_t)(time(NULL));

    if (registry->event_callback) {
        registry->event_callback("state_change", name, old_state, state,
                                 registry->event_callback_data);
    }

    return 0;
}

int proto_registry_add_dependency(protocol_registry_t *registry, const char *name,
                                  const char *dep_name)
{
    AIRY_CHECK(registry != NULL, AIRY_ERR_NULL_POINTER, "registry is NULL");
    AIRY_CHECK(name != NULL, AIRY_ERR_NULL_POINTER, "name is NULL");
    AIRY_CHECK(dep_name != NULL, AIRY_ERR_NULL_POINTER, "dep_name is NULL");

    proto_registry_entry_t *entry = proto_registry_find(registry, name);
    if (!entry)
        return AIRY_ERR_OUT_OF_MEMORY;

    if (entry->dependency_count >= PROTO_REGISTRY_MAX_DEPS)
        return AIRY_ERR_OVERFLOW;

    snprintf(entry->dependencies[entry->dependency_count].name, PROTO_REGISTRY_NAME_MAX_LEN, "%s",
             dep_name);
    entry->dependencies[entry->dependency_count].state = PROTO_STATE_UNREGISTERED;
    entry->dependency_count++;

    return 0;
}

bool proto_reg_check_deps(const proto_registry_entry_t *entry)
{
    if (!entry)
        return false;

    for (size_t i = 0; i < entry->dependency_count; i++) {
        if (entry->dependencies[i].state != PROTO_STATE_ACTIVE &&
            entry->dependencies[i].state != PROTO_STATE_READY)
            return false;
    }
    return true;
}

int proto_registry_activate(protocol_registry_t *registry, const char *name)
{
    if (!registry || !name) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "proto_registry_activate: failed");
        return AIRY_ERR_UNKNOWN;
    }

    proto_registry_entry_t *entry = proto_registry_find(registry, name);
    if (!entry)
        return AIRY_ERR_OUT_OF_MEMORY;

    if (!proto_reg_check_deps(entry)) {
        proto_registry_set_state(registry, name, PROTO_STATE_ERROR);
        return AIRY_ERR_IO;
    }

    return proto_registry_set_state(registry, name, PROTO_STATE_ACTIVE);
}

int proto_registry_deactivate(protocol_registry_t *registry, const char *name)
{
    AIRY_CHECK(registry != NULL, AIRY_ERR_NULL_POINTER, "registry is NULL");
    AIRY_CHECK(name != NULL, AIRY_ERR_NULL_POINTER, "name is NULL");

    proto_registry_entry_t *entry = proto_registry_find(registry, name);
    if (!entry)
        return AIRY_ERR_OUT_OF_MEMORY;

    return proto_registry_set_state(registry, name, PROTO_STATE_READY);
}

int proto_registry_heartbeat(protocol_registry_t *registry, const char *name)
{
    AIRY_CHECK(registry != NULL, AIRY_ERR_NULL_POINTER, "registry is NULL");
    AIRY_CHECK(name != NULL, AIRY_ERR_NULL_POINTER, "name is NULL");

    proto_registry_entry_t *entry = proto_registry_find(registry, name);
    if (!entry)
        return AIRY_ERR_OUT_OF_MEMORY;

    entry->last_heartbeat = (uint64_t)(time(NULL));

    for (size_t i = 0; i < registry->entry_count; i++) {
        for (size_t j = 0; j < registry->entries[i].dependency_count; j++) {
            if (strncmp(registry->entries[i].dependencies[j].name, name,
                        PROTO_REGISTRY_NAME_MAX_LEN - 1) == 0) {
                registry->entries[i].dependencies[j].state = entry->state;
            }
        }
    }

    return 0;
}

int proto_registry_record_request(protocol_registry_t *registry, const char *name, bool success,
                                  double latency_ms)
{
    if (!registry || !name) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "proto_registry_record_request: failed");
        return AIRY_ERR_UNKNOWN;
    }

    proto_registry_entry_t *entry = proto_registry_find(registry, name);
    if (!entry)
        return AIRY_ERR_OUT_OF_MEMORY;

    entry->request_count++;
    if (!success)
        entry->error_count++;

    double total_latency = entry->avg_latency_ms * (double)(entry->request_count - 1) + latency_ms;
    entry->avg_latency_ms = total_latency / (double)entry->request_count;

    return 0;
}

int proto_registry_set_event_callback(protocol_registry_t *registry,
                                      proto_registry_event_fn callback, void *user_data)
{
    AIRY_CHECK(registry != NULL, AIRY_ERR_NULL_POINTER, "registry is NULL");
    registry->event_callback = callback;
    registry->event_callback_data = user_data;
    return 0;
}

int proto_reg_builtins(protocol_registry_t *registry,
                                     const proto_builtin_def_t *defs, size_t count)
{
    AIRY_CHECK(registry != NULL, AIRY_ERR_NULL_POINTER, "registry is NULL");
    AIRY_CHECK(defs != NULL, AIRY_ERR_NULL_POINTER, "defs is NULL");

    int registered = 0;

    for (size_t i = 0; i < count; i++) {
        int ret = proto_registry_register(registry, defs[i].name, defs[i].version,
                                          defs[i].description, defs[i].category, defs[i].type,
                                          defs[i].capabilities, defs[i].adapter, defs[i].context);

        if (ret == 0) {
            proto_registry_entry_t *entry = proto_registry_find(registry, defs[i].name);
            if (entry) {
                entry->is_builtin = true;
                proto_registry_activate(registry, defs[i].name);
            }
            registered++;
        }
    }

    return registered;
}
