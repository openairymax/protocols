// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file test_a2a_adapter.c
 * @brief A2A v0.3.0 Protocol Adapter Unit Tests
 */
// @owner: team-B

#include "a2a_v03_adapter.h"

#include "airy_memory.h"
#include "error.h"

#include <assert.h>
#include "logging.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int tests_passed = 0;
static int tests_failed = 0;

#define TEST(name)                         \
    do {                                   \
        AIRY_LOG_INFO("  TEST: %s ... ", name); \
    } while (0)
#define PASS()            \
    do {                  \
        AIRY_LOG_INFO("PASS"); \
        tests_passed++;   \
    } while (0)
#define FAIL(msg)                   \
    do {                            \
        AIRY_LOG_ERROR("FAIL: %s", msg); \
        tests_failed++;             \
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

static void test_config_default(void)
{
    TEST("config_default returns valid config");
    a2a_v03_config_t cfg = a2a_v03_config_default();
    ASSERT_TRUE(cfg.default_timeout_ms > 0, "default timeout should be positive");
    ASSERT_TRUE(cfg.max_agents > 0, "max agents should be positive");
    PASS();
}

static void test_context_create_destroy(void)
{
    TEST("context create and destroy");
    a2a_v03_config_t cfg = a2a_v03_config_default();
    a2a_v03_context_t *ctx = a2a_v03_context_create(&cfg);
    ASSERT_NOT_NULL(ctx, "create should return non-NULL");
    a2a_v03_context_destroy(ctx);
    PASS();
}

static void test_context_create_null_config(void)
{
    TEST("context create with NULL config returns NULL");
    a2a_v03_context_t *ctx = a2a_v03_context_create(NULL);
    ASSERT_TRUE(ctx == NULL, "create with NULL config should return NULL");
    PASS();
}

static void test_register_agent_null(void)
{
    TEST("register_agent with NULL context returns error");
    int rc = a2a_v03_register_agent(NULL, NULL);
    ASSERT_TRUE(rc != 0, "register_agent with NULL should fail");
    PASS();
}

static void test_unregister_agent_null(void)
{
    TEST("unregister_agent with NULL context returns error");
    int rc = a2a_v03_unregister_agent(NULL, NULL);
    ASSERT_TRUE(rc != 0, "unregister_agent with NULL should fail");
    PASS();
}

static void test_version_constants(void)
{
    TEST("version constants are valid");
    ASSERT_TRUE(strlen(A2A_V03_VERSION) > 0, "A2A version should not be empty");
    ASSERT_TRUE(A2A_V03_MAX_AGENTS > 0, "max agents should be positive");
    ASSERT_TRUE(A2A_V03_MAX_TASKS > 0, "max tasks should be positive");
    ASSERT_TRUE(A2A_V03_MAX_MESSAGE_SIZE > 0, "max message size should be positive");
    ASSERT_TRUE(A2A_V03_DEFAULT_TIMEOUT_MS > 0, "default timeout should be positive");
    PASS();
}

static void test_get_agent_card_null(void)
{
    TEST("get_agent_card with NULL context returns NULL");
    const a2a_agent_card_t *card = a2a_v03_get_agent_card(NULL, "agent-1");
    ASSERT_TRUE(card == NULL, "NULL context should return NULL");
    PASS();
}

static void test_discover_agents_null(void)
{
    TEST("discover_agents with NULL context returns error");
    a2a_agent_card_t **results = NULL;
    size_t count = 0;
    int rc = a2a_v03_discover_agents(NULL, NULL, NULL, &results, &count);
    ASSERT_TRUE(rc != 0, "NULL context should fail");
    PASS();
}

static void test_create_task_null(void)
{
    TEST("create_task with NULL context returns error");
    int rc = a2a_v03_create_task(NULL, "agent-1", "desc", "{}", NULL);
    ASSERT_TRUE(rc != 0, "NULL context should fail");
    PASS();
}

static void test_send_message_null(void)
{
    TEST("send_message with NULL context returns error");
    int rc = a2a_v03_send_message(NULL, "agent-1", NULL, NULL, NULL);
    ASSERT_TRUE(rc != 0, "NULL context should fail");
    PASS();
}

static void test_set_task_handler_null(void)
{
    TEST("set_task_handler with NULL context returns error");
    int rc = a2a_v03_set_task_handler(NULL, NULL, NULL);
    ASSERT_TRUE(rc != 0, "NULL context should fail");
    PASS();
}

static void test_set_message_handler_null(void)
{
    TEST("set_message_handler with NULL context returns error");
    int rc = a2a_v03_set_message_handler(NULL, NULL, NULL);
    ASSERT_TRUE(rc != 0, "NULL context should fail");
    PASS();
}

static void test_route_request_null(void)
{
    TEST("route_request with NULL context returns error");
    int rc = a2a_v03_route_request(NULL, "method", "{}", NULL);
    ASSERT_TRUE(rc != 0, "NULL context should fail");
    PASS();
}

static void test_register_and_unregister_agent(void)
{
    TEST("register and unregister agent");
    a2a_v03_config_t cfg = a2a_v03_config_default();
    a2a_v03_context_t *ctx = a2a_v03_context_create(&cfg);
    ASSERT_NOT_NULL(ctx, "create should succeed");

    a2a_agent_card_t card = {0};
    card.id = "agent-test-01";
    card.name = "TestAgent";
    card.version = "1.0.0";
    card.capabilities = A2A_CAP_TASK_EXECUTION | A2A_CAP_MULTI_TURN;
    card.available = true;

    int rc = a2a_v03_register_agent(ctx, &card);
    ASSERT_TRUE(rc == 0, "register agent should succeed");
    ASSERT_TRUE(a2a_v03_get_agent_count(ctx) == 1, "agent count should be 1");

    const a2a_agent_card_t *fetched = a2a_v03_get_agent_card(ctx, "agent-test-01");
    ASSERT_NOT_NULL(fetched, "fetched agent should be non-NULL");
    ASSERT_TRUE(strcmp(fetched->id, "agent-test-01") == 0, "agent ID should match");

    rc = a2a_v03_unregister_agent(ctx, "agent-test-01");
    ASSERT_TRUE(rc == 0, "unregister agent should succeed");
    ASSERT_TRUE(a2a_v03_get_agent_count(ctx) == 0, "agent count should be 0");

    a2a_v03_context_destroy(ctx);
    PASS();
}

static void test_register_duplicate_agent(void)
{
    TEST("register duplicate agent updates existing");
    a2a_v03_config_t cfg = a2a_v03_config_default();
    a2a_v03_context_t *ctx = a2a_v03_context_create(&cfg);
    ASSERT_NOT_NULL(ctx, "create should succeed");

    a2a_agent_card_t card1 = {0};
    card1.id = "dup-agent";
    card1.name = "First";
    card1.capabilities = A2A_CAP_TASK_EXECUTION;
    a2a_v03_register_agent(ctx, &card1);

    a2a_agent_card_t card2 = {0};
    card2.id = "dup-agent";
    card2.name = "Second";
    card2.capabilities = A2A_CAP_TASK_EXECUTION | A2A_CAP_STREAMING;
    a2a_v03_register_agent(ctx, &card2);

    ASSERT_TRUE(a2a_v03_get_agent_count(ctx) == 1, "duplicate should not increase count");
    const a2a_agent_card_t *fetched = a2a_v03_get_agent_card(ctx, "dup-agent");
    ASSERT_NOT_NULL(fetched, "duplicate agent should be fetchable");
    ASSERT_TRUE(fetched->capabilities & A2A_CAP_STREAMING, "capabilities should be merged");

    a2a_v03_context_destroy(ctx);
    PASS();
}

static int test_task_handler(a2a_v03_context_t *ctx, const a2a_task_t *task,
                                  a2a_task_state_t *new_state, char **output_json, void *user_data)
{
    (void)ctx;
    (void)task;
    (void)new_state;
    (void)output_json;
    (void)user_data;
    return 0;
}

static void test_task_lifecycle(void)
{
    TEST("task create and cancel lifecycle");
    a2a_v03_config_t cfg = a2a_v03_config_default();
    a2a_v03_context_t *ctx = a2a_v03_context_create(&cfg);
    ASSERT_NOT_NULL(ctx, "create should succeed");

    a2a_agent_card_t card = {0};
    card.id = "worker-01";
    card.name = "Worker";
    card.capabilities = A2A_CAP_TASK_EXECUTION;
    a2a_v03_register_agent(ctx, &card);
    ASSERT_TRUE(a2a_v03_set_task_handler(ctx, test_task_handler, NULL) == 0,
                "register task handler should succeed");

    a2a_task_t *task = NULL;
    int rc = a2a_v03_create_task(ctx, "worker-01", "Test task", "{\"key\":\"val\"}", &task);
    ASSERT_TRUE(rc == 0, "create task should succeed");
    ASSERT_NOT_NULL(task, "task should be non-NULL");
    ASSERT_TRUE(task->state == A2A_TASK_SUBMITTED, "task should be in submitted state");

    rc = a2a_v03_cancel_task(ctx, task->id, "Done testing");
    ASSERT_TRUE(rc == 0, "cancel task should succeed");

    a2a_task_t *cancelled = NULL;
    rc = a2a_v03_get_task(ctx, task->id, &cancelled);
    ASSERT_TRUE(rc == 0, "get cancelled task should succeed");
    ASSERT_TRUE(cancelled->state == A2A_TASK_CANCELED, "task should be canceled");

    a2a_v03_context_destroy(ctx);
    PASS();
}

static void test_task_stats(void)
{
    TEST("task stats track active, completed and failed");
    a2a_v03_config_t cfg = a2a_v03_config_default();
    a2a_v03_context_t *ctx = a2a_v03_context_create(&cfg);
    ASSERT_NOT_NULL(ctx, "create should succeed");

    a2a_agent_card_t card = {0};
    card.id = "stats-worker";
    card.name = "StatsWorker";
    card.capabilities = A2A_CAP_TASK_EXECUTION;
    a2a_v03_register_agent(ctx, &card);
    ASSERT_TRUE(a2a_v03_set_task_handler(ctx, test_task_handler, NULL) == 0,
                "handler registration should succeed");

    const protocol_adapter_t *pa = a2a_v03_get_adapter();
    char buf[256];

    a2a_task_t *t1 = NULL;
    ASSERT_TRUE(a2a_v03_create_task(ctx, "stats-worker", "job-1", "{}", &t1) == 0,
                "create task should succeed");
    ASSERT_TRUE(pa->get_stats(ctx, buf, sizeof(buf)) == 0, "stats should render");
    ASSERT_TRUE(strstr(buf, "\"active\":1") != NULL, "one task should be active");

    ASSERT_TRUE(a2a_v03_update_task(ctx, t1->id, A2A_TASK_COMPLETED, "{\"ok\":true}", 1.0) == 0,
                "update to completed should succeed");
    ASSERT_TRUE(pa->get_stats(ctx, buf, sizeof(buf)) == 0, "stats should render");
    ASSERT_TRUE(strstr(buf, "\"completed\":1") != NULL, "one task should be completed");
    ASSERT_TRUE(strstr(buf, "\"active\":0") != NULL, "no task should remain active");

    a2a_task_t *t2 = NULL;
    ASSERT_TRUE(a2a_v03_create_task(ctx, "stats-worker", "job-2", "{}", &t2) == 0,
                "create second task should succeed");
    ASSERT_TRUE(a2a_v03_cancel_task(ctx, t2->id, "abort") == 0, "cancel should succeed");
    ASSERT_TRUE(pa->get_stats(ctx, buf, sizeof(buf)) == 0, "stats should render");
    ASSERT_TRUE(strstr(buf, "\"failed\":1") != NULL, "canceled task should count as failed");
    ASSERT_TRUE(strstr(buf, "\"active\":0") != NULL, "no task should remain active");

    a2a_v03_context_destroy(ctx);
    PASS();
}

static void test_get_task_nonexistent(void)
{
    TEST("get_task with nonexistent ID returns error");
    a2a_v03_config_t cfg = a2a_v03_config_default();
    a2a_v03_context_t *ctx = a2a_v03_context_create(&cfg);
    ASSERT_NOT_NULL(ctx, "create should succeed");

    a2a_task_t *task = NULL;
    int rc = a2a_v03_get_task(ctx, "no-such-task", &task);
    ASSERT_TRUE(rc != 0, "nonexistent task should fail");

    a2a_v03_context_destroy(ctx);
    PASS();
}

static void test_negotiate_null(void)
{
    TEST("negotiate with NULL context returns error");
    int rc = a2a_v03_negotiate(NULL, NULL, NULL, NULL);
    ASSERT_TRUE(rc != 0, "NULL context should fail");
    PASS();
}

static void test_destroy_handlers_null(void)
{
    TEST("destroy handlers with NULL do not crash");
    a2a_agent_card_destroy(NULL);
    a2a_task_destroy(NULL);
    a2a_message_destroy(NULL);
    a2a_negotiation_destroy(NULL);
    PASS();
}

static int test_message_handler(a2a_v03_context_t *ctx, const char *target_agent_id,
                                const a2a_message_t *message, a2a_message_t **response,
                                size_t *response_count, void *user_data)
{
    (void)ctx;
    (void)target_agent_id;
    (void)message;
    (void)user_data;

    a2a_message_t *msgs = (a2a_message_t *)AIRY_CALLOC(1, sizeof(a2a_message_t));
    if (!msgs)
        return AIRY_ERR_OUT_OF_MEMORY;
    msgs[0].role = AIRY_STRDUP("agent");
    msgs[0].type = A2A_MSG_TEXT;
    msgs[0].content_json = AIRY_STRDUP("{\"ok\":true}");
    if (!msgs[0].role || !msgs[0].content_json) {
        a2a_msgs_free(msgs, 1);
        return AIRY_ERR_OUT_OF_MEMORY;
    }
    *response = msgs;
    *response_count = 1;
    return AIRY_SUCCESS;
}

static void test_send_message_success(void)
{
    TEST("send_message with handler returns owned response array");
    a2a_v03_config_t cfg = a2a_v03_config_default();
    a2a_v03_context_t *ctx = a2a_v03_context_create(&cfg);
    ASSERT_NOT_NULL(ctx, "create should succeed");
    ASSERT_TRUE(a2a_v03_set_message_handler(ctx, test_message_handler, NULL) == 0,
                "set message handler should succeed");

    a2a_message_t msg = {0};
    msg.role = "user";
    msg.type = A2A_MSG_TEXT;
    msg.content_json = "hello";

    a2a_message_t *response = NULL;
    size_t count = 0;
    int rc = a2a_v03_send_message(ctx, "peer-01", &msg, &response, &count);
    ASSERT_TRUE(rc == 0, "send should succeed");
    ASSERT_TRUE(count == 1, "one response expected");
    ASSERT_NOT_NULL(response, "response array should be non-NULL");
    ASSERT_TRUE(response[0].content_json &&
                    strcmp(response[0].content_json, "{\"ok\":true}") == 0,
                "response content should match");
    a2a_msgs_free(response, count);

    char *json = NULL;
    rc = a2a_v03_route_request(
        ctx, "send_message",
        "{\"target_agent_id\":\"peer-01\",\"role\":\"user\",\"content\":\"hi\"}", &json);
    ASSERT_TRUE(rc == 0, "route send_message should succeed");
    ASSERT_NOT_NULL(json, "route output should be non-NULL");
    ASSERT_TRUE(strstr(json, "\"responses\"") != NULL, "route output should carry responses");
    ASSERT_TRUE(strstr(json, "\"count\":1") != NULL, "route output should report one response");
    AIRY_FREE(json);

    a2a_v03_context_destroy(ctx);
    PASS();
}

int main(void)
{
    AIRY_LOG_INFO("=== A2A v0.3.0 Adapter Unit Tests ===\n\n");

    test_config_default();
    test_context_create_destroy();
    test_context_create_null_config();
    test_version_constants();
    test_register_agent_null();
    test_unregister_agent_null();
    test_get_agent_card_null();
    test_discover_agents_null();
    test_create_task_null();
    test_send_message_null();
    test_send_message_success();
    test_set_task_handler_null();
    test_set_message_handler_null();
    test_route_request_null();
    test_negotiate_null();
    test_register_and_unregister_agent();
    test_register_duplicate_agent();
    test_task_lifecycle();
    test_task_stats();
    test_get_task_nonexistent();
    test_destroy_handlers_null();

    AIRY_LOG_INFO("\n=== Results: %d passed, %d failed ===\n", tests_passed, tests_failed);
    return tests_failed > 0 ? 1 : 0;
}
