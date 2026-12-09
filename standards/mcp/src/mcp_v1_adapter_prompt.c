// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file mcp_v1_adapter_prompt.c
 * @brief MCP v1.0 prompt domain (prompts/list, prompts/get).
 */

#include "mcp_v1_adapter_internal.h"

int mcp_v1_handle_prompts_list(mcp_v1_context_t *ctx, char **response_json)
{
    if (!ctx || !response_json) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "mcp_v1_handle_prompts_list: failed");
        return AIRY_ERR_UNKNOWN;
    }

    mcp_list_t list;
    int rc = mcp_list_open(&list, ctx->prompt_count, 512, "{\"prompts\":[");
    if (rc != 0)
        return rc;

    for (size_t i = 0; i < ctx->prompt_count; i++) {
        if (i > 0)
            mcp_list_append(&list, ",");
        char *name = json_string_escape(ctx->prompts[i].prompt.name);
        char *desc = json_string_escape(ctx->prompts[i].prompt.description);
        mcp_list_append(&list, "{\"name\":%s,\"description\":%s,\"arguments\":%s}", name, desc,
                        ctx->prompts[i].prompt.arguments_schema_json ?
                            ctx->prompts[i].prompt.arguments_schema_json :
                            "[]");
        AIRY_FREE(name);
        AIRY_FREE(desc);
    }

    *response_json = mcp_list_close(&list);
    return 0;
}

int mcp_v1_handle_prompts_get(mcp_v1_context_t *ctx, const char *name, const char *arguments_json,
                              char **response_json)
{
    if (!ctx || !name || !response_json) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "mcp_v1_handle_prompts_get: failed");
        return AIRY_ERR_UNKNOWN;
    }

    mcp_prompt_entry_t *found = NULL;
    for (size_t i = 0; i < ctx->prompt_count; i++) {
        if (strcmp(ctx->prompts[i].prompt.name, name) == 0) {
            found = &ctx->prompts[i];
            break;
        }
    }

    if (!found || !found->handler) {
        AIRY_LOG_WARN("prompt not found or no handler: name=%s, prompt_count=%zu", name,
                 ctx->prompt_count);
        *response_json = AIRY_STRDUP("{\"description\":\"Prompt not found\",\"messages\":[]}");
        airy_err_push_ex(AIRY_ERR_INVALID_PARAM, __FILE__, __LINE__, __func__,
                         "mcp_v1_adapter: invalid parameter");
        return AIRY_ERR_INVALID_PARAM;
    }

    mcp_sampling_message_t *messages = NULL;
    size_t message_count = 0;
    found->handler(name, arguments_json, &messages, &message_count, found->user_data);

    /* json_string_escape() 返回自带首尾双引号的 JSON 字符串，描述与
     * 文本字段都必须用 %s 直接落位，不能再补引号。 */
    char *name_esc = json_string_escape(name);
    if (!name_esc) {
        return AIRY_ERR_OUT_OF_MEMORY;
    }

    mcp_list_t list;
    int rc = mcp_list_open(&list, message_count, 1024, "{\"description\":");
    if (rc != 0) {
        AIRY_FREE(name_esc);
        return rc;
    }
    mcp_list_append(&list, "%s,\"messages\":[", name_esc);
    AIRY_FREE(name_esc);

    for (size_t i = 0; i < message_count && i < 100; i++) {
        if (i > 0)
            mcp_list_append(&list, ",");
        char *role = json_string_escape(messages[i].role ? messages[i].role : "");
        /* content 是 mcp_content_t 数组，文本消息取首个元素的 text 字段，
         * 不能把结构体地址强转成字符串。 */
        const char *text = "";
        if (messages[i].content && messages[i].content_count > 0 && messages[i].content[0].text) {
            text = messages[i].content[0].text;
        }
        char *text_esc = json_string_escape(text);
        if (role && text_esc) {
            mcp_list_append(&list, "{\"role\":%s,\"content\":{\"type\":\"text\",\"text\":%s}}",
                            role, text_esc);
        }
        AIRY_FREE(role);
        AIRY_FREE(text_esc);
    }

    *response_json = mcp_list_close(&list);
    return 0;
}
