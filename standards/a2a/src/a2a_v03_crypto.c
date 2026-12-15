// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file a2a_v03_crypto.c
 * @brief A2A v0.3 认证加密原语：SHA-256、HMAC-SHA256、常量时间比较与十六进制编码
 *
 * 自 a2a_v03_adapter_auth.c 拆出（0.1.21 G24），PROTO-002 签名与令牌生成
 * 共用的纯算法域，不持有认证状态，公共 API 与行为不变。
 */

#include "a2a_v03_adapter_internal.h"

#include <stddef.h>
#include <stdint.h>

void a2a_hex_encode(const uint8_t *data, size_t len, char *out, size_t out_size)
{
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < len && (i * 2 + 2) < out_size; i++) {
        out[i * 2] = hex[(data[i] >> 4) & 0x0F];
        out[i * 2 + 1] = hex[data[i] & 0x0F];
    }
    out[len * 2] = '\0';
}

/* ============================================================================
 * SHA-256 + HMAC-SHA256 (FIPS 180-4 / RFC 2104, self-contained C)
 *
 * PROTO-002 requires real HMAC-SHA256 for A2A signing; the old djb2 32-bit hash
 * had no key and no one-wayness, forgeable offline. Standard implementation below, no deps.
 * ============================================================================ */

typedef struct {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t data[64];
    size_t datalen;
} a2a_sha256_ctx_t;

static const uint32_t a2a_sha256_k[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

static uint32_t a2a_ror32(uint32_t x, unsigned n)
{
    return (x >> n) | (x << (32 - n));
}

static void a2a_sha256_transform(a2a_sha256_ctx_t *ctx)
{
    uint32_t w[64];
    for (size_t i = 0; i < 16; i++) {
        w[i] = ((uint32_t)ctx->data[i * 4] << 24) | ((uint32_t)ctx->data[i * 4 + 1] << 16) |
               ((uint32_t)ctx->data[i * 4 + 2] << 8) | (uint32_t)ctx->data[i * 4 + 3];
    }
    for (size_t i = 16; i < 64; i++) {
        uint32_t s0 = a2a_ror32(w[i - 15], 7) ^ a2a_ror32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = a2a_ror32(w[i - 2], 17) ^ a2a_ror32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = ctx->state[0], b = ctx->state[1], c = ctx->state[2], d = ctx->state[3];
    uint32_t e = ctx->state[4], f = ctx->state[5], g = ctx->state[6], h = ctx->state[7];
    for (size_t i = 0; i < 64; i++) {
        uint32_t S1 = a2a_ror32(e, 6) ^ a2a_ror32(e, 11) ^ a2a_ror32(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = h + S1 + ch + a2a_sha256_k[i] + w[i];
        uint32_t S0 = a2a_ror32(a, 2) ^ a2a_ror32(a, 13) ^ a2a_ror32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    ctx->state[0] += a;
    ctx->state[1] += b;
    ctx->state[2] += c;
    ctx->state[3] += d;
    ctx->state[4] += e;
    ctx->state[5] += f;
    ctx->state[6] += g;
    ctx->state[7] += h;
}

static void a2a_sha256_init(a2a_sha256_ctx_t *ctx)
{
    ctx->state[0] = 0x6a09e667;
    ctx->state[1] = 0xbb67ae85;
    ctx->state[2] = 0x3c6ef372;
    ctx->state[3] = 0xa54ff53a;
    ctx->state[4] = 0x510e527f;
    ctx->state[5] = 0x9b05688c;
    ctx->state[6] = 0x1f83d9ab;
    ctx->state[7] = 0x5be0cd19;
    ctx->bitlen = 0;
    ctx->datalen = 0;
}

static void a2a_sha256_update(a2a_sha256_ctx_t *ctx, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0; i < len; i++) {
        ctx->data[ctx->datalen++] = p[i];
        if (ctx->datalen == 64) {
            a2a_sha256_transform(ctx);
            ctx->bitlen += 512;
            ctx->datalen = 0;
        }
    }
}

static void a2a_sha256_final(a2a_sha256_ctx_t *ctx, uint8_t *out)
{
    uint64_t bitlen = ctx->bitlen + (uint64_t)ctx->datalen * 8;
    ctx->data[ctx->datalen++] = 0x80;
    if (ctx->datalen > 56) {
        while (ctx->datalen < 64)
            ctx->data[ctx->datalen++] = 0;
        a2a_sha256_transform(ctx);
        ctx->bitlen += 512;
        ctx->datalen = 0;
    }
    while (ctx->datalen < 56)
        ctx->data[ctx->datalen++] = 0;
    for (int i = 0; i < 8; i++)
        ctx->data[56 + i] = (uint8_t)(bitlen >> (56 - i * 8));
    a2a_sha256_transform(ctx);

    for (int i = 0; i < 8; i++) {
        out[i * 4] = (uint8_t)(ctx->state[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(ctx->state[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(ctx->state[i] >> 8);
        out[i * 4 + 3] = (uint8_t)ctx->state[i];
    }
}

void a2a_hmac_sha256(const void *key, size_t key_len, const void *msg, size_t msg_len,
                     uint8_t *out)
{
    uint8_t k[64];
    __builtin_memset(k, 0, sizeof(k));
    if (key_len > 64) {
        a2a_sha256_ctx_t c;
        a2a_sha256_init(&c);
        a2a_sha256_update(&c, key, key_len);
        a2a_sha256_final(&c, k);
    } else {
        __builtin_memcpy(k, key, key_len);
    }

    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; i++) {
        ipad[i] = k[i] ^ 0x36;
        opad[i] = k[i] ^ 0x5c;
    }

    a2a_sha256_ctx_t c;
    a2a_sha256_init(&c);
    a2a_sha256_update(&c, ipad, sizeof(ipad));
    a2a_sha256_update(&c, msg, msg_len);
    uint8_t inner[32];
    a2a_sha256_final(&c, inner);

    a2a_sha256_init(&c);
    a2a_sha256_update(&c, opad, sizeof(opad));
    a2a_sha256_update(&c, inner, sizeof(inner));
    a2a_sha256_final(&c, out);
}

int a2a_const_time_eq(const uint8_t *a, const uint8_t *b, size_t len)
{
    uint8_t diff = 0;
    for (size_t i = 0; i < len; i++)
        diff |= (uint8_t)(a[i] ^ b[i]);
    return (diff == 0) ? 1 : 0;
}

uint32_t a2a_simple_hash(const char *data, size_t len)
{
    uint32_t hash = 5381;
    for (size_t i = 0; i < len; i++) {
        hash = ((hash << 5) + hash) + (uint8_t)data[i];
    }
    return hash;
}
