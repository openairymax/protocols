/* SPDX-FileCopyrightText: 2026 SPHARX Ltd. */
/* SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0 */

/**
 * @file protocol_vendor_policy.h
 * @brief C 运行期厂商策略加载/查询（消费迁出的 Python 厂商清单）。
 *
 * Python 侧（ecosystem/manager/protocols/vendors/*.json，见
 * vendor_registry.py）负责编写厂商清单；本模块是其在 C 运行期的唯一消费
 * 入口：启动时扫描清单目录，把 id/协议版本/传输/能力/超时/限流固化为
 * 可查询策略，供协议装配与门禁读取，不再依赖编译期静态表。
 */

#ifndef AIRY_RT_PROTOCOL_VENDOR_POLICY_H
#define AIRY_RT_PROTOCOL_VENDOR_POLICY_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AIRY_VENDOR_POLICY_MAX 64
#define AIRY_VENDOR_ID_MAX 64
#define AIRY_VENDOR_NAME_MAX 64
#define AIRY_VENDOR_ENDPOINT_MAX 256
#define AIRY_VENDOR_ALIASES_MAX 256
#define AIRY_VENDOR_SOURCE_MAX 512

/** 能力位（与清单 registry.capabilities 名称对应）。 */
#define AIRY_VENDOR_CAP_STREAMING (1u << 0)
#define AIRY_VENDOR_CAP_TOOLS (1u << 1)
#define AIRY_VENDOR_CAP_EMBEDDINGS (1u << 2)
#define AIRY_VENDOR_CAP_VISION (1u << 3)
#define AIRY_VENDOR_CAP_REASONING (1u << 4)
#define AIRY_VENDOR_CAP_AUDIO (1u << 5)
#define AIRY_VENDOR_CAP_AGENT_DISCOVERY (1u << 6)
#define AIRY_VENDOR_CAP_CONSENSUS (1u << 7)

/** 单条厂商运行期策略（固定容量，加载后只读）。 */
typedef struct airy_vendor_policy {
    char id[AIRY_VENDOR_ID_MAX];
    char kind[32];
    char protocol_name[AIRY_VENDOR_NAME_MAX];
    char protocol_version[32];
    char transport_kind[32];
    char endpoint[AIRY_VENDOR_ENDPOINT_MAX];
    char aliases[AIRY_VENDOR_ALIASES_MAX];
    char source_path[AIRY_VENDOR_SOURCE_MAX];
    uint32_t capabilities;
    uint32_t default_timeout_ms;
    uint32_t heartbeat_interval_sec;
    uint32_t rate_limit_rpm;
    uint32_t rate_limit_tpm;
    uint32_t rate_limit_window_sec;
    uint32_t max_message_size;
} airy_vendor_policy_t;

/**
 * @brief 加载厂商清单目录。
 *
 * @p dir 为 NULL 时按优先级探测：AIRY_VENDOR_MANIFESTS_DIR、
 * $AIRY_HOME/config/protocols/vendors、当前工作目录下的
 * ecosystem/manager/protocols/vendors。重复调用先清空已加载项。
 *
 * @return 成功加载条数（>=0）；-1 参数/内存错误。
 */
int airy_vendor_policy_load(const char *dir);

/** @brief 已加载策略条数。 */
size_t airy_vendor_policy_count(void);

/** @brief 按下标取只读策略；越界返回 NULL。 */
const airy_vendor_policy_t *airy_vendor_policy_at(size_t index);

/**
 * @brief 按 id / protocol.name / registry.type / 别名查询。
 *
 * 大小写不敏感；未命中返回 NULL。
 */
const airy_vendor_policy_t *airy_vendor_policy_find(const char *name);

/** @brief 策略是否具备指定能力名（如 "streaming"）。 */
int airy_vendor_policy_has_capability(const airy_vendor_policy_t *policy,
                                      const char *capability);

/** @brief 清空已加载策略（进程退出或测试复位）。 */
void airy_vendor_policy_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* AIRY_RT_PROTOCOL_VENDOR_POLICY_H */
