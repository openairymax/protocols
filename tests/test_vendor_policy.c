// SPDX-FileCopyrightText: 2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file test_vendor_policy.c
 * @brief 厂商策略注册面机制测试：清单目录加载/字段固化、重复加载先清空、
 *        大小写不敏感多路查询（id/protocol.name/kind/别名）、重复 id 去重、
 *        坏清单跳过、能力位查询与越界/空参防护。
 */
// @owner: team-B

#include "protocol_vendor_policy.h"

#include "logging.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int tests_passed = 0;
static int tests_failed = 0;

#define TEST(name)                              \
    do {                                        \
        AIRY_LOG_INFO("  TEST: %s ... ", name); \
    } while (0)
#define PASS()                   \
    do {                         \
        AIRY_LOG_INFO("PASS");   \
        tests_passed++;          \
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

/* 运行期写入的临时清单目录（进程唯一，避免并发残留干扰）。 */
static char g_root[256];

static void write_manifest(const char *subdir, const char *file, const char *content)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", g_root, subdir);
    mkdir(path, 0700);
    snprintf(path, sizeof(path), "%s/%s/%s", g_root, subdir, file);
    FILE *f = fopen(path, "wb");
    if (!f)
        return;
    fwrite(content, 1, strlen(content), f);
    fclose(f);
}

static void remove_tree(const char *path)
{
    DIR *d;
    struct dirent *ent;

    d = opendir(path);
    if (!d)
        return;
    while ((ent = readdir(d)) != NULL) {
        char child[512];
        struct stat st;

        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
            continue;
        snprintf(child, sizeof(child), "%s/%s", path, ent->d_name);
        if (stat(child, &st) == 0 && S_ISDIR(st.st_mode))
            remove_tree(child);
        else
            unlink(child);
    }
    closedir(d);
    rmdir(path);
}

static void setup_manifests(void)
{
    snprintf(g_root, sizeof(g_root), "/tmp/airy_vpol_test_%d", (int)getpid());
    remove_tree(g_root);
    mkdir(g_root, 0700);

    /* 目录 A：两个厂商，字段覆盖面完整 */
    write_manifest("vendors_a", "alpha.json",
                   "{\n"
                   "  \"id\": \"vend_alpha\",\n"
                   "  \"kind\": \"integration\",\n"
                   "  \"protocol\": {\"name\": \"alpha_proto\", \"version\": \"2.1\"},\n"
                   "  \"registry\": {\"capabilities\": [\"streaming\", \"tools\", \"vision\"]},\n"
                   "  \"transport\": {\"kind\": \"http\", \"endpoint_default\": \"https://alpha.example/api\"},\n"
                   "  \"aliases\": [\"al-fa\", \"alphaalias\"],\n"
                   "  \"timeouts\": {\"default_ms\": 45000},\n"
                   "  \"heartbeat_interval_sec\": 30,\n"
                   "  \"rate_limit\": {\"rpm\": 120, \"tpm\": 90000, \"window_sec\": 60},\n"
                   "  \"limits\": {\"max_message_size\": 65536}\n"
                   "}\n");
    write_manifest("vendors_a", "beta.json",
                   "{\n"
                   "  \"id\": \"vend_beta\",\n"
                   "  \"kind\": \"probe\",\n"
                   "  \"protocol\": {\"name\": \"beta_proto\", \"version\": \"0.9\"},\n"
                   "  \"registry\": {\"capabilities\": [\"reasoning\", \"consensus\"]},\n"
                   "  \"transport\": {\"kind\": \"stdio\"},\n"
                   "  \"timeouts\": {\"default_ms\": 8000}\n"
                   "}\n");
    /* 目录 B：单厂商（验证重复加载先清空） */
    write_manifest("vendors_b", "only.json",
                   "{\n"
                   "  \"id\": \"vend_only\",\n"
                   "  \"protocol\": {\"name\": \"only_proto\", \"version\": \"1.0\"}\n"
                   "}\n");
    /* 目录 dup：同 id 大小写异体，先加载者生效、后者跳过 */
    write_manifest("dup", "one.json",
                   "{\n"
                   "  \"id\": \"dup\",\n"
                   "  \"protocol\": {\"name\": \"dup_proto\", \"version\": \"1.0.0\"}\n"
                   "}\n");
    write_manifest("dup", "two.json",
                   "{\n"
                   "  \"id\": \"DUP\",\n"
                   "  \"protocol\": {\"name\": \"dup_proto\", \"version\": \"9.9.9\"}\n"
                   "}\n");
    /* 目录 bad：缺 id 与非法 JSON 均不计入 */
    write_manifest("bad", "good.json",
                   "{\n  \"id\": \"good_one\",\n  \"kind\": \"probe\"\n}\n");
    write_manifest("bad", "no_id.json", "{\n  \"kind\": \"x\"\n}\n");
    write_manifest("bad", "broken.json", "{not json at all");
}

/* reset 语义：清空后 count 归零、越界与查询全部落空。 */
static void test_reset_clears_registry(void)
{
    TEST("reset empties the registry");

    airy_vendor_policy_reset();
    ASSERT_TRUE(airy_vendor_policy_count() == 0, "count must be 0 after reset");
    ASSERT_TRUE(airy_vendor_policy_at(0) == NULL, "at(0) must be NULL after reset");
    ASSERT_TRUE(airy_vendor_policy_find("vend_alpha") == NULL,
                "find must miss after reset");

    PASS();
}

/* 加载与字段固化：目录 A 两个清单逐字段核对，越界下标返回 NULL。 */
static void test_load_manifest_dir(void)
{
    TEST("load fixes manifest fields into read-only policies");

    char dir_a[512];
    snprintf(dir_a, sizeof(dir_a), "%s/vendors_a", g_root);
    int loaded = airy_vendor_policy_load(dir_a);
    ASSERT_TRUE(loaded == 2, "both manifests must load");
    ASSERT_TRUE(airy_vendor_policy_count() == 2, "count must be 2");

    const airy_vendor_policy_t *p0 = airy_vendor_policy_at(0);
    const airy_vendor_policy_t *p1 = airy_vendor_policy_at(1);
    ASSERT_NOT_NULL(p0, "at(0) must be valid");
    ASSERT_NOT_NULL(p1, "at(1) must be valid");
    ASSERT_TRUE(strcmp(p0->id, p1->id) != 0, "entries must be distinct");
    ASSERT_TRUE((strcmp(p0->id, "vend_alpha") == 0 ||
                 strcmp(p0->id, "vend_beta") == 0),
                "at(0) must be one of the loaded vendors");
    ASSERT_TRUE(airy_vendor_policy_at(2) == NULL, "at(2) must be NULL (out of range)");

    const airy_vendor_policy_t *alpha = airy_vendor_policy_find("vend_alpha");
    ASSERT_NOT_NULL(alpha, "alpha must be findable");
    ASSERT_TRUE(strcmp(alpha->kind, "integration") == 0, "kind must be fixed");
    ASSERT_TRUE(strcmp(alpha->protocol_name, "alpha_proto") == 0,
                "protocol.name must be fixed");
    ASSERT_TRUE(strcmp(alpha->protocol_version, "2.1") == 0,
                "protocol.version must be fixed");
    ASSERT_TRUE(strcmp(alpha->transport_kind, "http") == 0,
                "transport.kind must be fixed");
    ASSERT_TRUE(strcmp(alpha->endpoint, "https://alpha.example/api") == 0,
                "transport.endpoint_default must be fixed");
    ASSERT_TRUE(strcmp(alpha->aliases, "al-fa,alphaalias") == 0,
                "aliases must be joined with commas");
    ASSERT_TRUE(strstr(alpha->source_path, "alpha.json") != NULL,
                "source_path must record the manifest file");
    ASSERT_TRUE(alpha->default_timeout_ms == 45000, "timeouts.default_ms");
    ASSERT_TRUE(alpha->heartbeat_interval_sec == 30, "heartbeat_interval_sec");
    ASSERT_TRUE(alpha->rate_limit_rpm == 120, "rate_limit.rpm");
    ASSERT_TRUE(alpha->rate_limit_tpm == 90000, "rate_limit.tpm");
    ASSERT_TRUE(alpha->rate_limit_window_sec == 60, "rate_limit.window_sec");
    ASSERT_TRUE(alpha->max_message_size == 65536, "limits.max_message_size");
    ASSERT_TRUE(airy_vendor_policy_has_capability(alpha, "streaming") == 1,
                "streaming capability must be set");
    ASSERT_TRUE(airy_vendor_policy_has_capability(alpha, "tools") == 1,
                "tools capability must be set");
    ASSERT_TRUE(airy_vendor_policy_has_capability(alpha, "vision") == 1,
                "vision capability must be set");
    ASSERT_TRUE(airy_vendor_policy_has_capability(alpha, "embeddings") == 0,
                "unset capability must report 0");

    const airy_vendor_policy_t *beta = airy_vendor_policy_find("vend_beta");
    ASSERT_NOT_NULL(beta, "beta must be findable");
    ASSERT_TRUE(strcmp(beta->protocol_version, "0.9") == 0, "beta version");
    ASSERT_TRUE(strcmp(beta->transport_kind, "stdio") == 0, "beta transport");
    ASSERT_TRUE(beta->endpoint[0] == '\0', "missing endpoint must stay empty");
    ASSERT_TRUE(beta->aliases[0] == '\0', "missing aliases must stay empty");
    ASSERT_TRUE(airy_vendor_policy_has_capability(beta, "reasoning") == 1,
                "beta reasoning capability");
    ASSERT_TRUE(airy_vendor_policy_has_capability(beta, "consensus") == 1,
                "beta consensus capability");
    ASSERT_TRUE(airy_vendor_policy_has_capability(beta, "streaming") == 0,
                "beta must not inherit alpha capabilities");

    PASS();
}

/* 多路查询：id 大小写不敏感、protocol.name、别名、kind 命中；未命中
 * 与 NULL/空参落空。 */
static void test_find_lookup_paths(void)
{
    TEST("find resolves id / protocol.name / kind / alias case-insensitively");

    ASSERT_TRUE(airy_vendor_policy_find("VEND_ALPHA") != NULL,
                "id lookup is case-insensitive");
    ASSERT_TRUE(airy_vendor_policy_find("Alpha_Proto") != NULL,
                "protocol.name lookup is case-insensitive");
    ASSERT_TRUE(airy_vendor_policy_find("al-fa") != NULL, "alias lookup hits");
    ASSERT_TRUE(airy_vendor_policy_find("ALPHAALIAS") != NULL,
                "alias lookup is case-insensitive");
    ASSERT_TRUE(airy_vendor_policy_find("probe") != NULL, "kind lookup hits");
    ASSERT_TRUE(airy_vendor_policy_find("ghost") == NULL, "unknown name misses");
    ASSERT_TRUE(airy_vendor_policy_find("") == NULL, "empty name misses");
    ASSERT_TRUE(airy_vendor_policy_find(NULL) == NULL, "NULL name misses");

    PASS();
}

/* 能力名防护面：未知能力名与 NULL 入参一律 0。 */
static void test_has_capability_guardrails(void)
{
    TEST("has_capability rejects unknown names and NULL inputs");

    const airy_vendor_policy_t *alpha = airy_vendor_policy_find("vend_alpha");
    ASSERT_NOT_NULL(alpha, "alpha must be loaded for this test");
    ASSERT_TRUE(airy_vendor_policy_has_capability(alpha, "telepathy") == 0,
                "unknown capability name must report 0");
    ASSERT_TRUE(airy_vendor_policy_has_capability(NULL, "streaming") == 0,
                "NULL policy must report 0");
    ASSERT_TRUE(airy_vendor_policy_has_capability(alpha, NULL) == 0,
                "NULL capability must report 0");

    PASS();
}

/* 重复加载先清空：换目录后旧条目不残留。 */
static void test_load_replaces_previous(void)
{
    TEST("reload clears previously loaded entries");

    char dir_a[512];
    char dir_b[512];
    snprintf(dir_a, sizeof(dir_a), "%s/vendors_a", g_root);
    snprintf(dir_b, sizeof(dir_b), "%s/vendors_b", g_root);
    ASSERT_TRUE(airy_vendor_policy_load(dir_a) == 2, "load A");
    ASSERT_TRUE(airy_vendor_policy_load(dir_b) == 1, "load B");
    ASSERT_TRUE(airy_vendor_policy_count() == 1, "only B remains");
    ASSERT_TRUE(airy_vendor_policy_find("vend_alpha") == NULL,
                "stale entries must be dropped");
    ASSERT_NOT_NULL(airy_vendor_policy_find("vend_only"), "B entry present");

    PASS();
}

/* 重复 id 去重：大小写不敏感视为同一厂商，后者不覆盖先加载者。 */
static void test_duplicate_id_deduped(void)
{
    TEST("duplicate id (case-insensitive) keeps the first manifest only");

    char dir_dup[512];
    snprintf(dir_dup, sizeof(dir_dup), "%s/dup", g_root);
    int loaded = airy_vendor_policy_load(dir_dup);
    ASSERT_TRUE(loaded == 1, "second manifest must be skipped");
    ASSERT_TRUE(airy_vendor_policy_count() == 1, "count must stay 1");

    const airy_vendor_policy_t *by_lower = airy_vendor_policy_find("dup");
    const airy_vendor_policy_t *by_upper = airy_vendor_policy_find("DUP");
    ASSERT_NOT_NULL(by_lower, "lowercase id must resolve");
    ASSERT_TRUE(by_lower == by_upper, "both casings resolve to one entry");
    ASSERT_TRUE(strcmp(by_lower->protocol_version, "1.0.0") == 0 ||
                    strcmp(by_lower->protocol_version, "9.9.9") == 0,
                "exactly one manifest's version survived (readdir order free)");

    PASS();
}

/* 坏清单跳过：缺 id 与非法 JSON 不计入成功数，好清单照常加载。 */
static void test_invalid_manifests_skipped(void)
{
    TEST("manifests without id or with broken JSON are skipped");

    char dir_bad[512];
    snprintf(dir_bad, sizeof(dir_bad), "%s/bad", g_root);
    int loaded = airy_vendor_policy_load(dir_bad);
    ASSERT_TRUE(loaded == 1, "only the valid manifest loads");
    ASSERT_TRUE(airy_vendor_policy_count() == 1, "count reflects valid only");
    ASSERT_NOT_NULL(airy_vendor_policy_find("good_one"), "valid entry present");
    ASSERT_TRUE(airy_vendor_policy_find("x") == NULL,
                "no phantom entry from invalid files");

    PASS();
}

/* 目录不存在：返回 0 且清空既有状态。 */
static void test_load_missing_dir_returns_zero(void)
{
    TEST("loading a missing directory yields 0");

    char missing[512];
    snprintf(missing, sizeof(missing), "%s/no_such_dir", g_root);
    ASSERT_TRUE(airy_vendor_policy_load(missing) == 0, "missing dir returns 0");
    ASSERT_TRUE(airy_vendor_policy_count() == 0, "registry stays empty");

    PASS();
}

/* 探测路径：AIRY_VENDOR_MANIFESTS_DIR 在场时 load(NULL) 即加载该目录。 */
static void test_env_probe_airy_vendor_manifests_dir(void)
{
    TEST("load(NULL) probes AIRY_VENDOR_MANIFESTS_DIR first");

    airy_vendor_policy_reset();
    char env_dir[512];
    snprintf(env_dir, sizeof(env_dir), "%s/vendors_a", g_root);
    setenv("AIRY_VENDOR_MANIFESTS_DIR", env_dir, 1);
    int loaded = airy_vendor_policy_load(NULL);
    unsetenv("AIRY_VENDOR_MANIFESTS_DIR");
    ASSERT_TRUE(loaded == 2, "env-probed dir must load both manifests");
    ASSERT_TRUE(airy_vendor_policy_count() == 2, "count must be 2");
    ASSERT_NOT_NULL(airy_vendor_policy_find("vend_beta"), "probed entry present");

    PASS();
}

int main(void)
{
    setup_manifests();

    test_reset_clears_registry();
    test_load_manifest_dir();
    test_find_lookup_paths();
    test_has_capability_guardrails();
    test_load_replaces_previous();
    test_duplicate_id_deduped();
    test_invalid_manifests_skipped();
    test_load_missing_dir_returns_zero();
    test_env_probe_airy_vendor_manifests_dir();

    remove_tree(g_root);

    AIRY_LOG_INFO("==== vendor policy tests: %d passed, %d failed ====", tests_passed,
                  tests_failed);
    return tests_failed > 0 ? 1 : 0;
}
