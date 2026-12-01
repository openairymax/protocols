/* SPDX-FileCopyrightText: 2026 SPHARX Ltd. */
/* SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0 */

/**
 * @file protocol_vendor_policy.c
 * @brief C 运行期厂商策略加载/查询实现（消费 Python 迁出的厂商清单）。
 */

#include "protocol_vendor_policy.h"

#include "airy_dirent.h"
#include "airy_memory.h"
#include "json_key.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VENDOR_MANIFEST_MAX_BYTES (1024u * 1024u)

static airy_vendor_policy_t g_vendor_policies[AIRY_VENDOR_POLICY_MAX];
static size_t g_vendor_count;

static int vendor_eq_ci(const char *a, const char *b)
{
    if (!a || !b)
        return 0;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
            return 0;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

/* 把 JSON 字符串切片（含引号）去引号并做基础转义还原后写入 dst。 */
static int vendor_json_str(const char *json, const char *path, char *dst,
                           size_t cap, size_t *out_len)
{
    const char *v = NULL;
    size_t len = 0;
    size_t i;
    size_t o = 0;

    if (!dst || cap == 0u)
        return 0;
    dst[0] = '\0';
    if (airy_json_key_find(json, path, &v, &len) != AIRY_JSON_OK || !v || len < 2u ||
        v[0] != '"')
        return 0;
    v++;
    len -= 2u;
    for (i = 0; i < len && o + 1u < cap; i++) {
        char c = v[i];

        if (c == '\\' && i + 1u < len) {
            char e = v[++i];

            switch (e) {
            case 'n':
                c = '\n';
                break;
            case 'r':
                c = '\r';
                break;
            case 't':
                c = '\t';
                break;
            case '"':
            case '\\':
            case '/':
                c = e;
                break;
            default:
                /* \uXXXX 等：保留 u 及后续原样，清单字段本身为 ASCII。 */
                c = e;
                break;
            }
        }
        dst[o++] = c;
    }
    dst[o] = '\0';
    if (out_len)
        *out_len = o;
    return 1;
}

static uint32_t vendor_json_u32(const char *json, const char *path, uint32_t def)
{
    const char *v = NULL;
    size_t len = 0;
    char buf[32];
    char *end = NULL;
    unsigned long val;

    if (airy_json_key_find(json, path, &v, &len) != AIRY_JSON_OK || !v || len == 0u ||
        len >= sizeof(buf))
        return def;
    AIRY_MEMCPY(buf, v, len);
    buf[len] = '\0';
    if (!isdigit((unsigned char)buf[0]))
        return def;
    val = strtoul(buf, &end, 10);
    if (end == buf)
        return def;
    return (uint32_t)val;
}

static uint32_t vendor_capability_bit(const char *name, size_t len)
{
    if ((len == 9u && strncmp(name, "streaming", len) == 0))
        return AIRY_VENDOR_CAP_STREAMING;
    if ((len == 5u && strncmp(name, "tools", len) == 0) ||
        (len == 12u && strncmp(name, "tool_calling", len) == 0))
        return AIRY_VENDOR_CAP_TOOLS;
    if (len == 10u && strncmp(name, "embeddings", len) == 0)
        return AIRY_VENDOR_CAP_EMBEDDINGS;
    if (len == 6u && strncmp(name, "vision", len) == 0)
        return AIRY_VENDOR_CAP_VISION;
    if (len == 9u && strncmp(name, "reasoning", len) == 0)
        return AIRY_VENDOR_CAP_REASONING;
    if (len == 5u && strncmp(name, "audio", len) == 0)
        return AIRY_VENDOR_CAP_AUDIO;
    if (len == 15u && strncmp(name, "agent_discovery", len) == 0)
        return AIRY_VENDOR_CAP_AGENT_DISCOVERY;
    if (len == 9u && strncmp(name, "consensus", len) == 0)
        return AIRY_VENDOR_CAP_CONSENSUS;
    return 0u;
}

static uint32_t vendor_parse_caps(const char *json, const char *path)
{
    const char *arr = NULL;
    size_t arr_len = 0;
    uint32_t caps = 0u;
    size_t i;

    if (airy_json_key_find(json, path, &arr, &arr_len) != AIRY_JSON_OK || !arr ||
        arr_len < 2u || arr[0] != '[')
        return 0u;
    (void)arr_len;
    /* airy_json_arr_get 要求以 '[' 起始的可扫描文本；range 已含完整数组。 */
    for (i = 0;; i++) {
        const char *v = NULL;
        size_t vlen = 0;

        if (airy_json_arr_get(arr, i, &v, &vlen) != AIRY_JSON_OK)
            break;
        if (v && vlen >= 2u && v[0] == '"')
            caps |= vendor_capability_bit(v + 1, vlen - 2u);
    }
    return caps;
}

static void vendor_parse_aliases(const char *json, char *dst, size_t cap)
{
    const char *arr = NULL;
    size_t arr_len = 0;
    size_t i;
    size_t used = 0;

    dst[0] = '\0';
    if (airy_json_key_find(json, "aliases", &arr, &arr_len) != AIRY_JSON_OK) {
        if (airy_json_key_find(json, "registry.aliases", &arr, &arr_len) !=
            AIRY_JSON_OK)
            return;
    }
    if (!arr || arr_len < 2u || arr[0] != '[')
        return;
    for (i = 0;; i++) {
        const char *v = NULL;
        size_t vlen = 0;
        size_t n;

        if (airy_json_arr_get(arr, i, &v, &vlen) != AIRY_JSON_OK)
            break;
        if (!v || vlen < 2u || v[0] != '"')
            continue;
        n = vlen - 2u;
        if (used + n + 2u >= cap)
            break;
        if (used > 0u)
            dst[used++] = ',';
        AIRY_MEMCPY(dst + used, v + 1, n);
        used += n;
        dst[used] = '\0';
    }
}

static int vendor_load_file(const char *path)
{
    FILE *fp;
    long size;
    char *json;
    size_t rd;
    airy_vendor_policy_t *p;
    char id[AIRY_VENDOR_ID_MAX];
    size_t i;

    fp = fopen(path, "rb");
    if (!fp)
        return -1;
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return -1;
    }
    size = ftell(fp);
    if (size <= 0 || (size_t)size > VENDOR_MANIFEST_MAX_BYTES) {
        fclose(fp);
        return -1;
    }
    rewind(fp);
    json = (char *)AIRY_MALLOC((size_t)size + 1u);
    if (!json) {
        fclose(fp);
        return -1;
    }
    rd = fread(json, 1u, (size_t)size, fp);
    fclose(fp);
    json[rd] = '\0';
    if (rd == 0u) {
        AIRY_FREE(json);
        return -1;
    }

    if (!vendor_json_str(json, "id", id, sizeof(id), NULL) || !id[0]) {
        AIRY_FREE(json);
        return -1;
    }
    for (i = 0; i < g_vendor_count; i++) {
        if (vendor_eq_ci(g_vendor_policies[i].id, id)) {
            AIRY_FREE(json);
            return 0; /* 重复清单：先加载者生效 */
        }
    }
    if (g_vendor_count >= AIRY_VENDOR_POLICY_MAX) {
        AIRY_FREE(json);
        return -1;
    }

    p = &g_vendor_policies[g_vendor_count];
    AIRY_MEMSET(p, 0, sizeof(*p));
    snprintf(p->id, sizeof(p->id), "%s", id);
    vendor_json_str(json, "kind", p->kind, sizeof(p->kind), NULL);
    if (!vendor_json_str(json, "protocol.name", p->protocol_name,
                         sizeof(p->protocol_name), NULL))
        vendor_json_str(json, "registry.type", p->protocol_name,
                        sizeof(p->protocol_name), NULL);
    vendor_json_str(json, "protocol.version", p->protocol_version,
                    sizeof(p->protocol_version), NULL);
    vendor_json_str(json, "transport.kind", p->transport_kind,
                    sizeof(p->transport_kind), NULL);
    vendor_json_str(json, "transport.endpoint_default", p->endpoint,
                    sizeof(p->endpoint), NULL);
    vendor_parse_aliases(json, p->aliases, sizeof(p->aliases));
    snprintf(p->source_path, sizeof(p->source_path), "%s", path);

    p->capabilities = vendor_parse_caps(json, "registry.capabilities");
    p->default_timeout_ms = vendor_json_u32(json, "timeouts.default_ms", 0u);
    p->heartbeat_interval_sec =
        vendor_json_u32(json, "heartbeat_interval_sec", 0u);
    p->rate_limit_rpm = vendor_json_u32(json, "rate_limit.rpm", 0u);
    p->rate_limit_tpm = vendor_json_u32(json, "rate_limit.tpm", 0u);
    p->rate_limit_window_sec = vendor_json_u32(json, "rate_limit.window_sec", 0u);
    p->max_message_size = vendor_json_u32(json, "limits.max_message_size", 0u);

    g_vendor_count++;
    AIRY_FREE(json);
    return 1;
}

static int vendor_dir_has_manifest(const char *dir)
{
    DIR *d;
    struct dirent *ent;
    int found = 0;

    if (!dir || !dir[0])
        return 0;
    d = opendir(dir);
    if (!d)
        return 0;
    while ((ent = readdir(d)) != NULL) {
        size_t n = strlen(ent->d_name);

        if (n > 5u && strcmp(ent->d_name + n - 5u, ".json") == 0) {
            found = 1;
            break;
        }
    }
    closedir(d);
    return found;
}

static const char *vendor_default_dir(char *buf, size_t cap)
{
    const char *env = getenv("AIRY_VENDOR_MANIFESTS_DIR");
    const char *home;

    if (env && env[0] && vendor_dir_has_manifest(env))
        return env;
    env = getenv("AIRY_CONFIG_DIR");
    if (env && env[0]) {
        snprintf(buf, cap, "%s/protocols/vendors", env);
        if (vendor_dir_has_manifest(buf))
            return buf;
    }
    home = getenv("AIRY_HOME");
    if (home && home[0]) {
        snprintf(buf, cap, "%s/config/protocols/vendors", home);
        if (vendor_dir_has_manifest(buf))
            return buf;
    }
    snprintf(buf, cap, "ecosystem/manager/protocols/vendors");
    if (vendor_dir_has_manifest(buf))
        return buf;
    snprintf(buf, cap, "../ecosystem/manager/protocols/vendors");
    if (vendor_dir_has_manifest(buf))
        return buf;
    return NULL;
}

int airy_vendor_policy_load(const char *dir)
{
    char dir_buf[512];
    const char *root;
    DIR *d;
    struct dirent *ent;
    int loaded = 0;

    airy_vendor_policy_reset();
    root = (dir && dir[0]) ? dir : vendor_default_dir(dir_buf, sizeof(dir_buf));
    if (!root || !root[0])
        return 0;
    d = opendir(root);
    if (!d)
        return 0;
    while ((ent = readdir(d)) != NULL) {
        size_t n = strlen(ent->d_name);
        char path[768];
        int rc;

        if (n <= 5u || strcmp(ent->d_name + n - 5u, ".json") != 0)
            continue;
        snprintf(path, sizeof(path), "%s/%s", root, ent->d_name);
        rc = vendor_load_file(path);
        if (rc > 0)
            loaded += rc;
    }
    closedir(d);
    return loaded;
}

size_t airy_vendor_policy_count(void)
{
    return g_vendor_count;
}

const airy_vendor_policy_t *airy_vendor_policy_at(size_t index)
{
    return index < g_vendor_count ? &g_vendor_policies[index] : NULL;
}

const airy_vendor_policy_t *airy_vendor_policy_find(const char *name)
{
    size_t i;

    if (!name || !name[0])
        return NULL;
    for (i = 0; i < g_vendor_count; i++) {
        airy_vendor_policy_t *p = &g_vendor_policies[i];
        const char *tok = p->aliases;

        if (vendor_eq_ci(p->id, name) || vendor_eq_ci(p->protocol_name, name) ||
            vendor_eq_ci(p->kind, name))
            return p;
        while (tok && *tok) {
            const char *start = tok;
            size_t len;
            char item[128];

            while (*tok && (*tok == ',' || *tok == ' '))
                tok++;
            start = tok;
            while (*tok && *tok != ',' && *tok != ' ')
                tok++;
            len = (size_t)(tok - start);
            if (len > 0u && len < sizeof(item)) {
                AIRY_MEMCPY(item, start, len);
                item[len] = '\0';
                if (vendor_eq_ci(item, name))
                    return p;
            }
        }
    }
    return NULL;
}

int airy_vendor_policy_has_capability(const airy_vendor_policy_t *policy,
                                      const char *capability)
{
    uint32_t bit;

    if (!policy || !capability)
        return 0;
    bit = vendor_capability_bit(capability, strlen(capability));
    return bit != 0u && (policy->capabilities & bit) != 0u;
}

void airy_vendor_policy_reset(void)
{
    AIRY_MEMSET(g_vendor_policies, 0, sizeof(g_vendor_policies));
    g_vendor_count = 0;
}
