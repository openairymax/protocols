// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file a2a_v03_adapter_auth.c
 * @brief A2A v0.3 authentication and encryption domain (PROTO-002: API key / HMAC-SHA256 / token and session management).
 */

#include "a2a_v03_adapter_internal.h"

#include "airy_memory.h"
#include "platform.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "error.h"
#include "logging.h"

#define A2A_MAX_SESSIONS 128
#define A2A_MAX_TOKENS 256

typedef struct {
    bool initialized;
    a2a_auth_config_t config;
    a2a_auth_token_t tokens[A2A_MAX_TOKENS];
    size_t token_count;
    a2a_session_t sessions[A2A_MAX_SESSIONS];
    size_t session_count;
    int failed_attempts;
    uint64_t lockout_until;
} a2a_auth_state_t;

static a2a_auth_state_t g_a2a_auth = {0};

static void a2a_gen_token(char *token_buf, size_t buf_size, const char *agent_id,
                                      uint64_t timestamp)
{
    /* HMAC-SHA256-based pseudo-random token: token = hex(HMAC(secret, agent_id|timestamp)).
      * Unpredictable with a key; falls back to time-shuffling without one (insecure setups). */
    const char *src = agent_id ? agent_id : "anonymous";
    uint8_t raw[32];
    size_t src_len = strlen(src);
    if (src_len > 32)
        src_len = 32;

    if (g_a2a_auth.initialized && g_a2a_auth.config.secret_len > 0 &&
        g_a2a_auth.config.secret_len <= 64) {
        uint8_t msg[64];
        size_t off = 0;
        __builtin_memcpy(msg, src, src_len);
        off += src_len;
        for (int i = 0; i < 8; i++)
            msg[off++] = (uint8_t)(timestamp >> (i * 8));
        a2a_hmac_sha256(g_a2a_auth.config.shared_secret, g_a2a_auth.config.secret_len, msg, off,
                        raw);
    } else {
        for (size_t i = 0; i < sizeof(raw); i++) {
            raw[i] = (uint8_t)(a2a_simple_hash(src, src_len) ^ (timestamp >> (i % 8)) ^
                               (uint8_t)(i * 37 + 0xAB) ^ (uint8_t)((timestamp * (i + 1)) & 0xFF));
        }
    }

    a2a_hex_encode(raw, sizeof(raw), token_buf, buf_size);
    if (buf_size > 0)
        token_buf[buf_size - 1] = '\0';
}

int a2a_v03_auth_init(a2a_v03_context_t *ctx, const a2a_auth_config_t *auth_config)
{
    if (!ctx || !auth_config) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "a2a_v03_auth_init: failed");
        return AIRY_ERR_UNKNOWN;
    }

    AIRY_MEMSET(&g_a2a_auth, 0, sizeof(g_a2a_auth));
    g_a2a_auth.initialized = true;
    g_a2a_auth.config = *auth_config;

    if (g_a2a_auth.config.max_failed_attempts <= 0)
        g_a2a_auth.config.max_failed_attempts = A2A_MAX_FAILED_AUTH_ATTEMPTS;
    if (g_a2a_auth.config.token_ttl_sec == 0)
        g_a2a_auth.config.token_ttl_sec = A2A_TOKEN_EXPIRY_SEC;
    if (g_a2a_auth.config.max_sessions == 0)
        g_a2a_auth.config.max_sessions = A2A_MAX_SESSIONS;

    return 0;
}

void a2a_v03_auth_shutdown(a2a_v03_context_t *ctx)
{
    if (!ctx)
        return;

    for (size_t i = 0; i < g_a2a_auth.token_count; i++) {
        AIRY_MEMSET(&g_a2a_auth.tokens[i], 0, sizeof(g_a2a_auth.tokens[i]));
    }
    for (size_t i = 0; i < g_a2a_auth.session_count; i++) {
        AIRY_MEMSET(&g_a2a_auth.sessions[i], 0, sizeof(g_a2a_auth.sessions[i]));
    }

    AIRY_MEMSET(&g_a2a_auth.config.shared_secret, 0, sizeof(g_a2a_auth.config.shared_secret));
    AIRY_MEMSET(&g_a2a_auth, 0, sizeof(g_a2a_auth));
}

int a2a_v03_authenticate(a2a_v03_context_t *ctx, const char *agent_id, const char *credential,
                         a2a_auth_token_t **out_token)
{
    if (!ctx || !agent_id || !credential || !out_token) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "a2a_v03_authenticate: failed");
        return AIRY_ERR_UNKNOWN;
    }
    if (!g_a2a_auth.initialized) {
        airy_err_push_ex(AIRY_ERR_STATE_ERROR, __FILE__, __LINE__, __func__, "not initialized");
        return AIRY_ERR_STATE_ERROR;
    }

    uint64_t now = airy_time_wall_ms() / 1000;

    if (g_a2a_auth.lockout_until > 0 && now < g_a2a_auth.lockout_until) {
        AIRY_LOG_ERROR("authentication locked out: agent_id=%s, lockout_until=%llu, now=%llu", agent_id,
                  (unsigned long long)g_a2a_auth.lockout_until, (unsigned long long)now);

        airy_err_push_ex(
            AIRY_ERR_PERMISSION_DENIED, __FILE__, __LINE__, __func__,
            "a2a_v03_authenticate: authentication locked out (too many failed attempts)");
        return AIRY_ERR_PERMISSION_DENIED;
    }

    int cred_valid = 0;
    switch (g_a2a_auth.config.method) {
    case A2A_AUTH_API_KEY:

        cred_valid = (strlen(credential) == (size_t)g_a2a_auth.config.secret_len) &&
                     a2a_const_time_eq((const uint8_t *)credential,
                                       (const uint8_t *)g_a2a_auth.config.shared_secret,
                                       (size_t)g_a2a_auth.config.secret_len);
        break;
    case A2A_AUTH_HMAC_SHA256: {
        /* Credential is hex(HMAC-SHA256(shared_secret, agent_id)):
          * compute the expected value with real HMAC and compare in constant time (djb2 was forgeable) */
        if (g_a2a_auth.config.secret_len <= 0 || g_a2a_auth.config.secret_len > 64) {
            cred_valid = 0;
            break;
        }
        uint8_t expect[32];
        a2a_hmac_sha256(g_a2a_auth.config.shared_secret, g_a2a_auth.config.secret_len, agent_id,
                        strlen(agent_id), expect);
        char expect_hex[65];
        a2a_hex_encode(expect, sizeof(expect), expect_hex, sizeof(expect_hex));
        cred_valid =
            (strlen(credential) == 64) &&
            a2a_const_time_eq((const uint8_t *)expect_hex, (const uint8_t *)credential, 64);
        break;
    }
    case A2A_AUTH_NONE:
    default:
        cred_valid = 1;
        break;
    }

    if (!cred_valid) {
        AIRY_LOG_ERROR("authentication failed: agent_id=%s, method=%d, failed_attempts=%d", agent_id,
                  g_a2a_auth.config.method, g_a2a_auth.failed_attempts + 1);
        g_a2a_auth.failed_attempts++;
        if (g_a2a_auth.failed_attempts >= g_a2a_auth.config.max_failed_attempts) {
            g_a2a_auth.lockout_until = now + 300;
            g_a2a_auth.failed_attempts = 0;
        }
        airy_err_push_ex(AIRY_ERR_BUFFER_TOO_SMALL, __FILE__, __LINE__, __func__,
                         "operation failed");
        return AIRY_ERR_BUFFER_TOO_SMALL;
    }

    g_a2a_auth.failed_attempts = 0;

    if (g_a2a_auth.token_count >= A2A_MAX_TOKENS) {
        __builtin_memmove(&g_a2a_auth.tokens[0], &g_a2a_auth.tokens[1],
                          (A2A_MAX_TOKENS - 1) * sizeof(a2a_auth_token_t));
        g_a2a_auth.token_count--;
    }

    a2a_auth_token_t *tok = &g_a2a_auth.tokens[g_a2a_auth.token_count++];
    AIRY_MEMSET(tok, 0, sizeof(*tok));

    AIRY_STRNCPY_TERM(tok->agent_id, agent_id, sizeof(tok->agent_id));
    tok->issued_at = now;
    tok->expires_at = now + g_a2a_auth.config.token_ttl_sec;
    tok->permissions = 0xFFFFFFFF;
    tok->valid = true;

    a2a_gen_token(tok->token, sizeof(tok->token), agent_id, now);

    *out_token = tok;
    return 0;
}

int a2a_v03_verify_token(a2a_v03_context_t *ctx, const char *token_str,
                         a2a_auth_token_t **out_token)
{
    if (!ctx || !token_str || !out_token) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "a2a_v03_verify_token: failed");
        return AIRY_ERR_UNKNOWN;
    }
    if (!g_a2a_auth.initialized) {
        airy_err_push_ex(AIRY_ERR_STATE_ERROR, __FILE__, __LINE__, __func__, "not initialized");
        return AIRY_ERR_STATE_ERROR;
    }

    uint64_t now = airy_time_wall_ms() / 1000;

    for (size_t i = 0; i < g_a2a_auth.token_count; i++) {
        a2a_auth_token_t *tok = &g_a2a_auth.tokens[i];
        if (!tok->valid)
            continue;
        if (strcmp(tok->token, token_str) != 0)
            continue;

        if (now >= tok->expires_at) {
            AIRY_LOG_WARN("token expired: agent_id=%s, expires_at=%llu, now=%llu", tok->agent_id,
                     (unsigned long long)tok->expires_at, (unsigned long long)now);
            tok->valid = false;
            airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__, "operation failed");
            return AIRY_ERR_UNKNOWN;
        }

        if (out_token)
            *out_token = tok;
        return 0;
    }

    airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__, "operation failed");
    AIRY_LOG_WARN("token not found or invalid: token_count=%zu", g_a2a_auth.token_count);
    return AIRY_ERR_UNKNOWN;
}

int a2a_v03_invalidate_token(a2a_v03_context_t *ctx, const char *token_str)
{
    if (!ctx || !token_str) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "a2a_v03_invalidate_token: invalid parameter");
        return AIRY_ERR_UNKNOWN;
    }

    for (size_t i = 0; i < g_a2a_auth.token_count; i++) {
        if (g_a2a_auth.tokens[i].valid && strcmp(g_a2a_auth.tokens[i].token, token_str) == 0) {
            AIRY_MEMSET(&g_a2a_auth.tokens[i], 0, sizeof(g_a2a_auth.tokens[i]));
            return 0;
        }
    }

    airy_err_push_ex(AIRY_ERR_NULL_POINTER, __FILE__, __LINE__, __func__,
                     "memset: error AIRY_ERR_NULL_POINTER");
    return AIRY_ERR_NULL_POINTER;
}

const char *a2a_v03_sign_request(a2a_v03_context_t *ctx, const char *method,
                                 const char *params_json, const char *token_str,
                                 char *out_signature, size_t sig_buf_size)
{
    if (!ctx || !method || !params_json || !out_signature || sig_buf_size < 65)
        return NULL;
    if (!g_a2a_auth.initialized)
        return NULL;

    /* Signed message: method|params|token.
      * Note: the old code embedded the current timestamp, so verification failed unless
      * it ran in the same millisecond; replay protection comes from the session/token TTL. */
    char sign_data[4096];
    int len = snprintf(sign_data, sizeof(sign_data), "%s|%s|%s", method, params_json,
                       token_str ? token_str : "");
    if (len <= 0 || len >= (int)sizeof(sign_data))
        return NULL;

    if (g_a2a_auth.config.method == A2A_AUTH_HMAC_SHA256 && g_a2a_auth.config.secret_len > 0 &&
        g_a2a_auth.config.secret_len <= 64) {
        uint8_t mac[32];
        a2a_hmac_sha256(g_a2a_auth.config.shared_secret, g_a2a_auth.config.secret_len, sign_data,
                        (size_t)len, mac);
        a2a_hex_encode(mac, sizeof(mac), out_signature, sig_buf_size);
        return out_signature;
    }
    if (g_a2a_auth.config.secret_len > 0 && g_a2a_auth.config.secret_len <= 64) {
        uint8_t mac[32];
        a2a_hmac_sha256(g_a2a_auth.config.shared_secret, g_a2a_auth.config.secret_len, sign_data,
                        (size_t)len, mac);
        a2a_hex_encode(mac, sizeof(mac), out_signature, sig_buf_size);
        return out_signature;
    }
    uint32_t hash = a2a_simple_hash(sign_data, (size_t)len);
    snprintf(out_signature, sig_buf_size, "%08x%08x%08x%08x", hash, hash ^ 0xA5A5A5A5,
             hash ^ 0x5A5A5A5A, hash ^ 0x12345678);
    return out_signature;
}

int a2a_v03_verify_signature(a2a_v03_context_t *ctx, const char *method, const char *params_json,
                             const char *signature, const char *token_str)
{
    if (!ctx || !method || !params_json || !signature) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "a2a_v03_verify_signature: failed");
        return AIRY_ERR_UNKNOWN;
    }

    char expected[65];
    if (!a2a_v03_sign_request(ctx, method, params_json, token_str, expected, sizeof(expected))) {
        airy_err_push_ex(AIRY_ERR_NULL_POINTER, __FILE__, __LINE__, __func__, "operation failed");
        return AIRY_ERR_NULL_POINTER;
    }

    if (strlen(signature) >= 64 &&
        a2a_const_time_eq((const uint8_t *)expected, (const uint8_t *)signature, 64) == 1)
        return 0;
    AIRY_LOG_ERROR("signature verification failed: method=%s, expected vs actual mismatch", method);
    airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__, "operation failed");
    return AIRY_ERR_UNKNOWN;
}

int a2a_v03_create_session(a2a_v03_context_t *ctx, const char *remote_agent_id,
                           a2a_auth_method_t auth_method, a2a_crypto_method_t crypto_method,
                           a2a_session_t **out_session)
{
    if (!ctx || !remote_agent_id || !out_session) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "a2a_v03_create_session: failed");
        return AIRY_ERR_UNKNOWN;
    }
    if (!g_a2a_auth.initialized) {
        airy_err_push_ex(AIRY_ERR_STATE_ERROR, __FILE__, __LINE__, __func__, "not initialized");
        return AIRY_ERR_STATE_ERROR;
    }

    if (g_a2a_auth.session_count >= g_a2a_auth.config.max_sessions) {
        size_t oldest_idx = 0;
        uint64_t oldest_time = UINT64_MAX;
        for (size_t i = 0; i < g_a2a_auth.session_count; i++) {
            if (g_a2a_auth.sessions[i].last_activity < oldest_time) {
                oldest_time = g_a2a_auth.sessions[i].last_activity;
                oldest_idx = i;
            }
        }
        AIRY_MEMSET(&g_a2a_auth.sessions[oldest_idx], 0, sizeof(a2a_session_t));
        g_a2a_auth.sessions[oldest_idx] = g_a2a_auth.sessions[g_a2a_auth.session_count - 1];
        g_a2a_auth.session_count--;
    }

    uint64_t now = airy_time_wall_ms();

    a2a_session_t *sess = &g_a2a_auth.sessions[g_a2a_auth.session_count++];
    AIRY_MEMSET(sess, 0, sizeof(*sess));

    snprintf(sess->session_id, sizeof(sess->session_id), "sess_%s_%" PRIu64 "_%08x",
             remote_agent_id, (uint64_t)(now / 1000),
             a2a_simple_hash(remote_agent_id, strlen(remote_agent_id)));

    AIRY_STRNCPY_TERM(sess->remote_agent_id, remote_agent_id, sizeof(sess->remote_agent_id));
    sess->auth_method = auth_method;
    sess->crypto_method = crypto_method;
    sess->created_at = now;
    sess->last_activity = now;
    sess->authenticated = (auth_method != A2A_AUTH_NONE);
    sess->encrypted = (crypto_method != A2A_CRYPTO_NONE);

    *out_session = sess;
    return 0;
}

int a2a_v03_validate_session(a2a_v03_context_t *ctx, const char *session_id,
                             a2a_session_t **out_session)
{
    if (!ctx || !session_id || !out_session) {
        airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__,
                         "a2a_v03_validate_session: failed");
        return AIRY_ERR_UNKNOWN;
    }

    for (size_t i = 0; i < g_a2a_auth.session_count; i++) {
        a2a_session_t *sess = &g_a2a_auth.sessions[i];

        if (strncmp(sess->session_id, session_id, sizeof(sess->session_id)) != 0)
            continue;

        uint64_t now = airy_time_wall_ms();
        uint64_t age_sec = (now - sess->created_at) / 1000;

        if (age_sec > (uint64_t)g_a2a_auth.config.token_ttl_sec * 2) {
            AIRY_LOG_WARN("session expired: session_id=%s, age_sec=%llu, ttl=%d", sess->session_id,
                     (unsigned long long)age_sec, g_a2a_auth.config.token_ttl_sec * 2);
            AIRY_MEMSET(sess, 0, sizeof(*sess));

            airy_err_push_ex(AIRY_ERR_STATE_ERROR, __FILE__, __LINE__, __func__,
                             "a2a_v03_validate_session: session expired");
            return AIRY_ERR_STATE_ERROR;
        }

        sess->last_activity = now;
        sess->request_count++;

        if (out_session)
            *out_session = sess;
        return 0;
    }

    airy_err_push_ex(AIRY_ERR_UNKNOWN, __FILE__, __LINE__, __func__, "operation failed");
    return AIRY_ERR_UNKNOWN;
}

void a2a_v03_destroy_session(a2a_v03_context_t *ctx, const char *session_id)
{
    if (!ctx || !session_id)
        return;

    for (size_t i = 0; i < g_a2a_auth.session_count; i++) {
        if (strncmp(g_a2a_auth.sessions[i].session_id, session_id,
                    sizeof(g_a2a_auth.sessions[i].session_id)) == 0) {
            AIRY_MEMSET(&g_a2a_auth.sessions[i], 0, sizeof(a2a_session_t));
            return;
        }
    }
}

size_t a2a_v03_get_active_session_count(a2a_v03_context_t *ctx)
{
    (void)ctx;
    return g_a2a_auth.session_count;
}

const char *a2a_auth_method_string(a2a_auth_method_t method)
{
    switch (method) {
    case A2A_AUTH_NONE:
        return "none";
    case A2A_AUTH_API_KEY:
        return "api_key";
    case A2A_AUTH_HMAC_SHA256:
        return "hmac-sha256";
    case A2A_AUTH_JWT_BEARER:
        return "jwt-bearer";
    default:
        return "unknown";
    }
}

const char *a2a_crypto_method_string(a2a_crypto_method_t method)
{
    switch (method) {
    case A2A_CRYPTO_NONE:
        return "none";
    case A2A_CRYPTO_AES_128_GCM:
        return "aes-128-gcm";
    case A2A_CRYPTO_AES_256_GCM:
        return "aes-256-gcm";
    default:
        return "unknown";
    }
}
