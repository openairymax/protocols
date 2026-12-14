// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

// @owner: team-B
/**
 * @file mcp_v1_adapter_registry.c
 * @brief MCP v1.0 注册域：工具/资源/模板/提示词的登记与容量增长。
 *
 * 与生命周期分离：本件只做「登记表写入」，不分配上下文、不释放上下文，
 * 容量上限来自配置（max_tools/max_resources）与编译期常量。
 */

#include "mcp_v1_adapter.h"
#include "mcp_v1_adapter_internal.h"

int mcp_v1_register_tool(mcp_v1_context_t *ctx, const mcp_tool_t *tool, mcp_tool_handler_t handler,
                         void *user_data)
{
    /* handler 允许为空（迟绑定），登记与执行能力解耦。 */
    if (!ctx || !tool) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "mcp_v1_register_tool: failed");
        return AIRY_ERR_UNKNOWN;
    }
    if (ctx->tool_count >= ctx->config.max_tools) {
        airy_err_push_ex(AIRY_ERR_INVALID_PARAM, __FILE__, __LINE__, __func__,
                         "mcp_v1_adapter: invalid parameter");
        return AIRY_ERR_INVALID_PARAM;
    }

    if (ctx->tool_count >= ctx->tool_capacity) {
        size_t new_cap = ctx->tool_capacity * 2;
        mcp_tool_entry_t *new_tools = AIRY_REALLOC(ctx->tools, new_cap * sizeof(mcp_tool_entry_t));
        if (!new_tools) {
            airy_err_push_ex(AIRY_ERR_NULL_POINTER, __FILE__, __LINE__, __func__,
                             "mcp_v1_adapter: null pointer");
            return AIRY_ERR_NULL_POINTER;
        }
        ctx->tools = new_tools;
        ctx->tool_capacity = new_cap;
    }

    mcp_tool_entry_t *entry = &ctx->tools[ctx->tool_count];
    entry->tool.name = strdup_safe(tool->name);
    entry->tool.description = strdup_safe(tool->description);
    entry->tool.input_schema_json = strdup_safe(tool->input_schema_json);
    entry->tool.required_caps = tool->required_caps;
    entry->handler = handler;
    entry->user_data = user_data;
    ctx->tool_count++;

    return 0;
}

int mcp_v1_register_resource(mcp_v1_context_t *ctx, const mcp_resource_t *resource,
                             mcp_resource_handler_t handler, void *user_data)
{
    if (!ctx || !resource) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "mcp_v1_register_resource: failed");
        return AIRY_ERR_UNKNOWN;
    }
    if (ctx->resource_count >= ctx->config.max_resources) {
        airy_err_push_ex(AIRY_ERR_INVALID_PARAM, __FILE__, __LINE__, __func__,
                         "mcp_v1_adapter: invalid parameter");
        return AIRY_ERR_INVALID_PARAM;
    }

    if (ctx->resource_count >= ctx->resource_capacity) {
        size_t new_cap = ctx->resource_capacity * 2;
        mcp_resource_entry_t *new_res =
            AIRY_REALLOC(ctx->resources, new_cap * sizeof(mcp_resource_entry_t));
        if (!new_res) {
            airy_err_push_ex(AIRY_ERR_NULL_POINTER, __FILE__, __LINE__, __func__,
                             "mcp_v1_adapter: null pointer");
            return AIRY_ERR_NULL_POINTER;
        }
        ctx->resources = new_res;
        ctx->resource_capacity = new_cap;
    }

    mcp_resource_entry_t *entry = &ctx->resources[ctx->resource_count];
    entry->resource.uri = strdup_safe(resource->uri);
    entry->resource.name = strdup_safe(resource->name);
    entry->resource.description = strdup_safe(resource->description);
    entry->resource.mime_type = strdup_safe(resource->mime_type);
    entry->handler = handler;
    entry->user_data = user_data;
    ctx->resource_count++;

    return 0;
}

int mcp_v1_register_resource_template(mcp_v1_context_t *ctx,
                                      const mcp_resource_template_t *template)
{
    if (!ctx || !template) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "mcp_v1_register_resource_template: failed");
        return AIRY_ERR_UNKNOWN;
    }

    if (ctx->template_count >= ctx->template_capacity) {
        size_t new_cap = ctx->template_capacity * 2;
        mcp_resource_template_t *new_tpl =
            AIRY_REALLOC(ctx->resource_templates, new_cap * sizeof(mcp_resource_template_t));
        if (!new_tpl) {
            airy_err_push_ex(AIRY_ERR_NULL_POINTER, __FILE__, __LINE__, __func__,
                             "mcp_v1_adapter: null pointer");
            return AIRY_ERR_NULL_POINTER;
        }
        ctx->resource_templates = new_tpl;
        ctx->template_capacity = new_cap;
    }

    mcp_resource_template_t *entry = &ctx->resource_templates[ctx->template_count];
    entry->uri_template = strdup_safe(template->uri_template);
    entry->name = strdup_safe(template->name);
    entry->description = strdup_safe(template->description);
    entry->mime_type = strdup_safe(template->mime_type);
    ctx->template_count++;

    return 0;
}

int mcp_v1_register_prompt(mcp_v1_context_t *ctx, const mcp_prompt_t *prompt,
                           mcp_prompt_handler_t handler, void *user_data)
{
    if (!ctx || !prompt) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "mcp_v1_register_prompt: failed");
        return AIRY_ERR_UNKNOWN;
    }
    if (ctx->prompt_count >= MCP_V1_MAX_PROMPTS) {
        airy_err_push_ex(AIRY_ERR_INVALID_PARAM, __FILE__, __LINE__, __func__,
                         "mcp_v1_adapter: invalid parameter");
        return AIRY_ERR_INVALID_PARAM;
    }

    if (ctx->prompt_count >= ctx->prompt_capacity) {
        size_t new_cap = ctx->prompt_capacity * 2;
        mcp_prompt_entry_t *new_prompts =
            AIRY_REALLOC(ctx->prompts, new_cap * sizeof(mcp_prompt_entry_t));
        if (!new_prompts) {
            airy_err_push_ex(AIRY_ERR_NULL_POINTER, __FILE__, __LINE__, __func__,
                             "mcp_v1_adapter: null pointer");
            return AIRY_ERR_NULL_POINTER;
        }
        ctx->prompts = new_prompts;
        ctx->prompt_capacity = new_cap;
    }

    mcp_prompt_entry_t *entry = &ctx->prompts[ctx->prompt_count];
    entry->prompt.name = strdup_safe(prompt->name);
    entry->prompt.description = strdup_safe(prompt->description);
    entry->prompt.arguments_schema_json = strdup_safe(prompt->arguments_schema_json);
    entry->handler = handler;
    entry->user_data = user_data;
    ctx->prompt_count++;

    return 0;
}
