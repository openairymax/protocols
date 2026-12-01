/* SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd. */
/* SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0 */

/* @owner: team-B */
/**
 * @file protocol_registry.h
 * @brief Protocol registry center - unified protocol discovery & management.
 *
 * The protocol registry is a core component of the AgentRT protocol system:
 * 1. protocol adapter register/unregister/discovery
 * 2. protocol capability query and matching
 * 3. protocol version management
 * 4. protocol dependency tracking
 * 5. runtime statistics and monitoring
 * 6. hot load/unload support
 *
 * The registry is a pure mechanism: it carries no vendor-specific
 * knowledge. Concrete protocol entries are supplied by the assembly layer
 * via proto_registry_register() or proto_reg_builtins().
 *
 * @since 2.1.0
 */

#ifndef AIRY_RT_PROTOCOL_REGISTRY_H
#define AIRY_RT_PROTOCOL_REGISTRY_H

#include "airy_protocol_interface.h"
#include "unified_protocol.h"

#include "airy_abi.h"

AIRY_ABI_BEGIN

#define PROTO_REGISTRY_VERSION "2.1.0"
#define PROTO_REGISTRY_MAX_ADAPTERS 32
#define PROTO_REGISTRY_MAX_DEPS 16
#define PROTO_REGISTRY_NAME_MAX_LEN 64
#define PROTO_REGISTRY_DESC_MAX_LEN 256

typedef enum {
    PROTO_CAT_CORE = 0,
    PROTO_CAT_STANDARD,
    PROTO_CAT_INTEGRATION,
    PROTO_CAT_FRAMEWORK,
    PROTO_CAT_CUSTOM,
    PROTO_CATEGORY_COUNT
} proto_category_t;

typedef enum {
    PROTO_STATE_UNREGISTERED = 0,
    PROTO_STATE_REGISTERED,
    PROTO_STATE_INITIALIZING,
    PROTO_STATE_READY,
    PROTO_STATE_ACTIVE,
    PROTO_STATE_DEGRADED,
    PROTO_STATE_ERROR,
    PROTO_STATE_SHUTDOWN
} proto_state_t;

typedef struct {
    char name[PROTO_REGISTRY_NAME_MAX_LEN];
    proto_state_t state;
} proto_dependency_t;

typedef struct {
    char name[PROTO_REGISTRY_NAME_MAX_LEN];
    char version[32];
    char description[PROTO_REGISTRY_DESC_MAX_LEN];
    proto_category_t category;
    proto_type_t type;
    uint32_t capabilities;
    proto_state_t state;
    const protocol_adapter_t *adapter;
    void *context;
    proto_dependency_t dependencies[PROTO_REGISTRY_MAX_DEPS];
    size_t dependency_count;
    uint64_t registered_at;
    uint64_t activated_at;
    uint64_t last_heartbeat;
    uint64_t request_count;
    uint64_t error_count;
    double avg_latency_ms;
    bool is_builtin;
} proto_registry_entry_t;

typedef struct {
    size_t total_entries;
    size_t active_entries;
    size_t builtin_entries;
    size_t custom_entries;
    uint64_t total_requests;
    uint64_t total_errors;
    double total_uptime_sec;
    double avg_system_latency_ms;
} proto_registry_stats_t;

typedef struct protocol_registry_s protocol_registry_t;

typedef int (*proto_registry_event_fn)(const char *event_name, const char *entry_name,
                                       proto_state_t old_state, proto_state_t new_state,
                                       void *user_data);

protocol_registry_t *proto_registry_create(void);
void proto_registry_destroy(protocol_registry_t *registry);

/**
 * @brief Get the process-wide registry, creating it on first use.
 *
 * Mechanism-level singleton accessor: lets independently linked modules share
 * one registry instance without threading a handle through every layer. The
 * instance is owned by the mechanism; destroy it only to reset the singleton.
 * Call it during single-threaded startup before worker threads are spawned.
 */
protocol_registry_t *proto_registry_get(void);

const char *proto_registry_version(void);

/**
 * Descriptor for a built-in protocol entry supplied by the assembly layer.
 * Pure mechanism: no vendor names are embedded in the registry itself.
 *
 * adapter/context are optional injection seams owned by the assembly layer;
 * the registry only stores the pointers it is handed, so it stays unaware of
 * which concrete adapter (if any) backs an entry.
 */
typedef struct {
    const char *name;
    const char *version;
    const char *description;
    proto_category_t category;
    proto_type_t type;
    uint32_t capabilities;
    const protocol_adapter_t *adapter;
    void *context;
} proto_builtin_def_t;

int proto_registry_register(protocol_registry_t *registry, const char *name, const char *version,
                            const char *description, proto_category_t category, proto_type_t type,
                            uint32_t capabilities, const protocol_adapter_t *adapter,
                            void *context);

int proto_registry_unregister(protocol_registry_t *registry, const char *name);

proto_registry_entry_t *proto_registry_find(protocol_registry_t *registry, const char *name);

proto_registry_entry_t *proto_registry_find_by_type(protocol_registry_t *registry,
                                                    proto_type_t type);

proto_registry_entry_t *proto_registry_find_by_capability(protocol_registry_t *registry,
                                                          uint32_t required_caps);

size_t proto_registry_list_all(protocol_registry_t *registry, proto_registry_entry_t **entries);

size_t proto_registry_list_by_category(protocol_registry_t *registry, proto_category_t category,
                                       proto_registry_entry_t **entries);

size_t proto_registry_list_active(protocol_registry_t *registry, proto_registry_entry_t **entries);

int proto_registry_set_state(protocol_registry_t *registry, const char *name, proto_state_t state);

int proto_registry_add_dependency(protocol_registry_t *registry, const char *name,
                                  const char *dep_name);

bool proto_reg_check_deps(const proto_registry_entry_t *entry);

int proto_registry_activate(protocol_registry_t *registry, const char *name);

int proto_registry_deactivate(protocol_registry_t *registry, const char *name);

int proto_registry_heartbeat(protocol_registry_t *registry, const char *name);

int proto_registry_record_request(protocol_registry_t *registry, const char *name, bool success,
                                  double latency_ms);

int proto_registry_get_statistics(protocol_registry_t *registry, proto_registry_stats_t *stats);

/**
 * @brief 协议健康检查：真实调用每个条目的 is_connected 槽参与判定。
 *
 * 对已注入 adapter 且提供 is_connected 的条目探测连接态：ACTIVE/READY 掉线
 * 置为 DEGRADED，DEGRADED 恢复则回升 ACTIVE。未提供 is_connected 的条目视为
 * 健康。*healthy / *degraded 可为 NULL。
 */
int proto_registry_health_check(protocol_registry_t *registry, size_t *healthy, size_t *degraded);

int proto_registry_export_json(protocol_registry_t *registry, char *json_buffer,
                               size_t buffer_size);

int proto_registry_set_event_callback(protocol_registry_t *registry,
                                      proto_registry_event_fn callback, void *user_data);

int proto_reg_builtins(protocol_registry_t *registry,
                                     const proto_builtin_def_t *defs, size_t count);

const char *proto_category_to_string(proto_category_t cat);
const char *proto_state_to_string(proto_state_t state);

AIRY_ABI_END

#endif /* AIRY_RT_PROTOCOL_REGISTRY_H */
