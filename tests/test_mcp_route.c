// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file test_mcp_route.c
 * @brief MCP v1.0 路由可达性测试：sampling/createMessage 与 completion/complete
 */
// @owner: team-B

#include "mcp_v1_adapter.h"

#include "logging.h"
#include "unified_protocol.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int tests_passed = 0;
static int tests_failed = 0;

#define TEST(name)                              \
    do {                                        \
        AIRY_LOG_INFO("  TEST: %s ... ", name); \
    } while (0)
#define PASS()               \
    do {                     \
        AIRY_LOG_INFO("PASS"); \
        tests_passed++;      \
    } while (0)
#define FAIL(msg)                        \
    do {                                 \
        AIRY_LOG_ERROR("FAIL: %s", msg); \
        tests_failed++;                  \
    } while (0)
#define ASSERT_TRUE(cond, msg) \
    do {                       \
        if (!(cond)) {         \
            FAIL(msg);         \
            return;            \
        }                      \
    } while (0)
#define ASSERT_NOT_NULL(p, msg) \
    do {                        \
        if ((p) == NULL) {      \
            FAIL(msg);          \
            return;             \
        }                       \
    } while (0)

static void sampling_stub(const mcp_sampling_params_t *params, mcp_sampling_result_t *result,
                          void *user_data)
{
    (void)user_data;
    result->model = strdup("stub-model");
    result->content = calloc(1, sizeof(*result->content));
    if (result->content) {
        result->content[0].type = MCP_CONTENT_TEXT;
        result->content[0].text = strdup(params->message_count > 0 ? "hello" : "empty");
        result->content_count = 1;
    }
    result->stop_reason = strdup("end_turn");
}

static void completion_stub(const mcp_completion_request_t *request,
                            mcp_completion_result_t *result, void *user_data)
{
    (void)request;
    (void)user_data;
    result->values = calloc(2, sizeof(*result->values));
    if (result->values) {
        result->values[0] = strdup("alpha");
        result->values[1] = strdup("beta");
        result->value_count = 2;
        result->total = 2;
    }
}

/* 适配器 vtable 的 req 是 unified_message_t（与 a2a_d 的调用点同契约），
 * 不是原始 JSON 文本：直接塞字符串会让 method 读到结构体外的内存。 */
static int call_route(mcp_v1_context_t *ctx, const char *method, const char *params,
                      void **resp)
{
    unified_message_t msg;
    memset(&msg, 0, sizeof(msg));
    snprintf(msg.method, sizeof(msg.method), "%s", method);
    msg.payload = (void *)params;
    msg.payload_size = strlen(params);
    return mcp_v1_get_adapter()->handle_request(ctx, &msg, resp);
}

static void test_route_sampling(void)
{
    TEST("sampling/createMessage is routable");
    mcp_v1_config_t cfg = mcp_v1_config_default();
    mcp_v1_context_t *ctx = mcp_v1_context_create(&cfg);
    ASSERT_NOT_NULL(ctx, "create should succeed");

    const char *params =
        "{\"model\":\"m\",\"messages\":[{\"role\":\"user\",\"content\":{\"type\":\"text\","
        "\"text\":\"hi\"}}]}";
    void *resp = NULL;
    int rc = call_route(ctx, "sampling/createMessage", params, &resp);
    ASSERT_TRUE(rc == 0 && resp != NULL, "sampling must be routed, not Method not found");
    ASSERT_TRUE(strstr((const char *)resp, "sampling not supported") != NULL,
                "unregistered sampling must answer with an explicit error");
    free(resp);

    ASSERT_TRUE(mcp_v1_set_sampling_handler(ctx, sampling_stub, NULL) == 0,
                "register sampling handler");
    resp = NULL;
    rc = call_route(ctx, "sampling/createMessage", params, &resp);
    ASSERT_TRUE(rc == 0 && resp != NULL, "sampling call should succeed");
    ASSERT_TRUE(strstr((const char *)resp, "\"model\":\"stub-model\"") != NULL,
                "response must carry the handler model");
    ASSERT_TRUE(strstr((const char *)resp, "hello") != NULL,
                "response must carry the handler content");
    free(resp);
    mcp_v1_context_destroy(ctx);
    PASS();
}

static void test_route_completion(void)
{
    TEST("completion/complete is routable");
    mcp_v1_config_t cfg = mcp_v1_config_default();
    mcp_v1_context_t *ctx = mcp_v1_context_create(&cfg);
    ASSERT_NOT_NULL(ctx, "create should succeed");

    const char *params =
        "{\"ref\":{\"type\":\"ref/prompt\",\"name\":\"greeting\"},"
        "\"argument\":{\"name\":\"tone\",\"value\":\"a\"}}";
    void *resp = NULL;
    int rc = call_route(ctx, "completion/complete", params, &resp);
    ASSERT_TRUE(rc == 0 && resp != NULL, "completion must be routed");
    ASSERT_TRUE(strstr((const char *)resp, "completion not supported") != NULL,
                "unregistered completion must answer with an explicit error");
    free(resp);

    ASSERT_TRUE(mcp_v1_set_completion_handler(ctx, completion_stub, NULL) == 0,
                "register completion handler");
    resp = NULL;
    rc = call_route(ctx, "completion/complete", params, &resp);
    ASSERT_TRUE(rc == 0 && resp != NULL, "completion call should succeed");
    ASSERT_TRUE(strstr((const char *)resp, "\"alpha\"") != NULL,
                "response must carry the handler values");
    ASSERT_TRUE(strstr((const char *)resp, "\"hasMore\":false") != NULL,
                "response must carry the hasMore flag");
    free(resp);
    mcp_v1_context_destroy(ctx);
    PASS();
}

int main(void)
{
    AIRY_LOG_INFO("=== MCP v1.0 Route Tests ===\n\n");

    test_route_sampling();
    test_route_completion();

    AIRY_LOG_INFO("\n=== Results: %d passed, %d failed ===\n", tests_passed, tests_failed);
    return tests_failed > 0 ? 1 : 0;
}
