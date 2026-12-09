// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file test_mcp_json.c
 * @brief MCP v1.0 工具响应 JSON 编码回归测试（0.1.21 P1 MCP 转义）
 *
 * @note 覆盖目标: 超过 4KB 且含引号、反斜杠、换行、制表符与控制字符的
 *       工具结果必须完整输出且可被标准 JSON 解析；未命中工具的报错文本
 *       不得因二次加引号而破坏结构；prompts/get 的消息文本与名称同样
 *       必须转义后以裸值落位。
 */

// @owner: team-B
#include "mcp_v1_adapter.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int tests_passed = 0;
static int tests_failed = 0;

#define TEST(name) printf("  TEST: %s ... ", name)
#define PASS()                          \
    do {                                \
        printf("PASS\n");               \
        tests_passed++;                 \
    } while (0)
#define FAIL(msg)                       \
    do {                                \
        printf("FAIL: %s\n", msg);      \
        tests_failed++;                 \
    } while (0)
#define ASSERT_TRUE(cond, msg)          \
    do {                                \
        if (!(cond)) {                  \
            FAIL(msg);                  \
            return;                     \
        }                               \
    } while (0)

/* 字符串之外统计括号配对，字符串之内拒绝未转义引号与裸控制字符。 */
static int json_ok(const char *json)
{
    int in_str = 0;
    int esc = 0;
    int braces = 0;
    int brackets = 0;

    for (const char *p = json; *p; p++) {
        char c = *p;
        if (in_str) {
            if (esc) {
                esc = 0;
            } else if (c == '\\') {
                esc = 1;
            } else if (c == '"') {
                in_str = 0;
            } else if ((unsigned char)c < 0x20) {
                return 0;
            }
            continue;
        }
        switch (c) {
        case '"': in_str = 1; break;
        case '{': braces++; break;
        case '}': if (--braces < 0) return 0; break;
        case '[': brackets++; break;
        case ']': if (--brackets < 0) return 0; break;
        default: break;
        }
    }
    return !in_str && !esc && braces == 0 && brackets == 0;
}

static void big_handler(const char *name, const char *args, mcp_content_t **results,
                        size_t *count, bool *is_error, void *ud)
{
    static const char seed[] = "quote:\" slash:\\ newline:\n tab:\t ctrl:\x01 utf8:\xe4\xbd\xa0";
    const size_t seed_len = sizeof(seed) - 1;
    const size_t reps = 96;
    (void)name;
    (void)args;
    (void)ud;

    *results = NULL;
    *count = 0;
    *is_error = true;

    char *text = malloc(seed_len * reps + 1);
    mcp_content_t *content = calloc(1, sizeof(*content));
    if (!text || !content) {
        free(text);
        free(content);
        return;
    }
    for (size_t i = 0; i < reps; i++)
        memcpy(text + i * seed_len, seed, seed_len);
    text[seed_len * reps] = '\0';

    content->type = MCP_CONTENT_TEXT;
    content->text = text;
    *results = content;
    *count = 1;
    *is_error = false;
}

static void test_tools_call_large_escaped(void)
{
    TEST("tools/call returns escaped >4KB result");
    mcp_v1_config_t cfg = mcp_v1_config_default();
    mcp_v1_context_t *ctx = mcp_v1_context_create(&cfg);
    ASSERT_TRUE(ctx != NULL, "create should succeed");

    mcp_tool_t tool = {0};
    tool.name = "echo_big";
    tool.description = "large escaped payload";
    tool.input_schema_json = "{\"type\":\"object\"}";
    tool.required_caps = MCP_CAP_TOOLS;
    ASSERT_TRUE(mcp_v1_register_tool(ctx, &tool, big_handler, NULL) == 0, "register should succeed");

    char *resp = NULL;
    int rc = mcp_v1_handle_tools_call(ctx, "echo_big", "{}", &resp);
    ASSERT_TRUE(rc == 0, "call should succeed");
    ASSERT_TRUE(resp != NULL, "response should be non-NULL");
    ASSERT_TRUE(strlen(resp) > 4096, "response must not be truncated below 4KB");
    ASSERT_TRUE(strstr(resp, "\\\"") != NULL, "quotes must be escaped");
    ASSERT_TRUE(strstr(resp, "\\n") != NULL, "newlines must be escaped");
    ASSERT_TRUE(strstr(resp, "\\u0001") != NULL, "control chars must be escaped");
    ASSERT_TRUE(json_ok(resp), "response must be valid JSON");

    free(resp);
    mcp_v1_context_destroy(ctx);
    PASS();
}

static void test_tools_call_missing_escaped(void)
{
    TEST("tools/call escapes unknown tool name");
    mcp_v1_config_t cfg = mcp_v1_config_default();
    mcp_v1_context_t *ctx = mcp_v1_context_create(&cfg);
    ASSERT_TRUE(ctx != NULL, "create should succeed");

    char *resp = NULL;
    const char *name = "no\"such\\tool\nname";
    int rc = mcp_v1_handle_tools_call(ctx, name, "{}", &resp);
    ASSERT_TRUE(rc != 0, "unknown tool should report an error");
    ASSERT_TRUE(resp != NULL, "error response should be non-NULL");
    ASSERT_TRUE(strstr(resp, "Tool not found: ") != NULL, "error text should be present");
    ASSERT_TRUE(strstr(resp, "\"\"") == NULL, "name must not be double quoted");
    ASSERT_TRUE(json_ok(resp), "error response must be valid JSON");

    free(resp);
    mcp_v1_context_destroy(ctx);
    PASS();
}

static char *json_dup(const char *s)
{
    size_t len = strlen(s) + 1;
    char *copy = malloc(len);
    if (copy)
        memcpy(copy, s, len);
    return copy;
}

static void prompt_echo_handler(const char *name, const char *args,
                                mcp_sampling_message_t **messages, size_t *count, void *ud)
{
    (void)name;
    (void)args;
    (void)ud;

    mcp_sampling_message_t *msgs = calloc(2, sizeof(*msgs));
    mcp_content_t *first = calloc(1, sizeof(*first));
    mcp_content_t *second = calloc(1, sizeof(*second));
    if (!msgs || !first || !second) {
        free(msgs);
        free(first);
        free(second);
        return;
    }

    first->type = MCP_CONTENT_TEXT;
    first->text = json_dup("say \"hi\"");
    second->type = MCP_CONTENT_TEXT;
    second->text = json_dup("line1\nline2");
    if (!first->text || !second->text) {
        free(first->text);
        free(second->text);
        free(first);
        free(second);
        free(msgs);
        return;
    }

    msgs[0].role = json_dup("user");
    msgs[0].content = first;
    msgs[0].content_count = 1;
    msgs[1].role = json_dup("assistant");
    msgs[1].content = second;
    msgs[1].content_count = 1;

    *messages = msgs;
    *count = 2;
}

static void test_prompts_get_escaped(void)
{
    TEST("prompts/get escapes message text");
    mcp_v1_config_t cfg = mcp_v1_config_default();
    mcp_v1_context_t *ctx = mcp_v1_context_create(&cfg);
    ASSERT_TRUE(ctx != NULL, "create should succeed");

    mcp_prompt_t prompt = {0};
    prompt.name = "greet\"me";
    prompt.description = "prompt with quote";
    prompt.arguments_schema_json = "[]";
    ASSERT_TRUE(mcp_v1_register_prompt(ctx, &prompt, prompt_echo_handler, NULL) == 0,
                "register prompt should succeed");

    char *resp = NULL;
    int rc = mcp_v1_handle_prompts_get(ctx, prompt.name, "{}", &resp);
    ASSERT_TRUE(rc == 0, "prompts/get should succeed");
    ASSERT_TRUE(resp != NULL, "response should be non-NULL");
    ASSERT_TRUE(strstr(resp, "\"text\":\"say \\\"hi\\\"\"") != NULL,
                "quoted text must be escaped without doubling quotes");
    ASSERT_TRUE(strstr(resp, "\"text\":\"line1\\nline2\"") != NULL,
                "newlines must be escaped");
    ASSERT_TRUE(strstr(resp, "\"text\":\"\"") == NULL, "text must not be empty");
    ASSERT_TRUE(strstr(resp, "\"description\":\"greet\\\"me\"") != NULL,
                "prompt name must be escaped in description");
    ASSERT_TRUE(strstr(resp, "\"role\":\"\"") == NULL, "role must not be empty");
    ASSERT_TRUE(json_ok(resp), "response must be valid JSON");

    free(resp);
    mcp_v1_context_destroy(ctx);
    PASS();
}

int main(void)
{
    printf("=== MCP v1.0 JSON encoding tests ===\n");

    test_tools_call_large_escaped();
    test_tools_call_missing_escaped();
    test_prompts_get_escaped();

    printf("\n=== Results: %d passed, %d failed ===\n", tests_passed, tests_failed);
    return tests_failed > 0 ? 1 : 0;
}
