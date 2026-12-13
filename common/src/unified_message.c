// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

// @owner: team-B
/**
 * @file unified_message.c
 * @brief 统一消息对象的生命周期、编码与名字解析。
 *
 * 自 unified_protocol.c 拆出（G24 单文件体量）：本件只处理「消息对象本身」
 * ——释放、序列化为 JSON、词数统计与协议名的字符串解析；协议栈的创建、
 * 适配器登记与收发路由仍留在 unified_protocol.c。两侧共用
 * unified_protocol.h 的公开契约，不另设私有头。
 */

#include "unified_protocol.h"

#include "airy_memory.h"
#include "error.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

void unified_message_destroy(unified_message_t *message)
{
    if (!message)
        return;

    // Note: payload is not freed here; the caller manages it
    AIRY_MEMSET(message, 0, sizeof(unified_message_t));
}

int umsg_to_json(const unified_message_t *umsg, void **out_data, size_t *out_size)
{
    const char *payload = umsg->payload ? (const char *)umsg->payload : "";
    size_t payload_len = umsg->payload_size;
    size_t buf_size = 256 + payload_len;
    char *buf = (char *)AIRY_MALLOC(buf_size);
    if (!buf) {
        airy_err_push_ex(AIRY_ERR_OUT_OF_MEMORY, __FILE__, __LINE__, __func__,
                         "umsg_to_json: oom");
        return AIRY_ERR_OUT_OF_MEMORY;
    }
    int written =
        snprintf(buf, buf_size,
                 "{\"protocol\":%d,\"direction\":%d,\"timestamp\":%llu,\"payload\":\"%.*s\"}",
                 (int)umsg->protocol, (int)umsg->direction, (unsigned long long)umsg->timestamp,
                 (int)payload_len, payload);
    if (written < 0 || (size_t)written >= buf_size) {
        AIRY_FREE(buf);
        airy_err_push_ex(AIRY_ERR_IO, __FILE__, __LINE__, __func__,
                         "umsg_to_json: snprintf failed");
        return AIRY_ERR_IO;
    }
    *out_data = buf;
    *out_size = (size_t)written;
    return 0;
}

int uword_count(const char *text)
{
    if (!text || !*text)
        return 0;
    int words = 0, in_word = 0;
    for (; *text; text++) {
        if (isalnum((unsigned char)*text) || (*text & 0x80)) {
            if (!in_word) {
                words++;
                in_word = 1;
            }
        } else
            in_word = 0;
    }
    return words > 0 ? words : 1;
}

protocol_type_t protocol_type_from_string(const char *str)
{
    if (!str)
        return PROTOCOL_CUSTOM;

    if (strcasecmp(str, "json-rpc") == 0 || strcasecmp(str, "http") == 0)
        return AIRY_PROTOCOL_JSON_RPC;
    if (strcasecmp(str, "mcp") == 0 || strcasecmp(str, "mcp_v1") == 0)
        return AIRY_PROTOCOL_MCP;
    if (strcasecmp(str, "a2a") == 0 || strcasecmp(str, "a2a_v03") == 0)
        return AIRY_PROTOCOL_A2A;

    /* Vendor names are resolved by name through the registry, not here. */
    return PROTOCOL_CUSTOM;
}
