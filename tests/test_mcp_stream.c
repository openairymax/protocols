// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file test_mcp_stream.c
 * @brief MCP SSE 帧格式回归（0.1.21 §45.23 P0-4）。
 *
 * 旧实现把空字段拼成 ": \n"，该行是 SSE 注释，客户端会连同其后的 data
 * 一起丢弃；事件由此只剩 event 行而无载荷。本用例按字节断言整帧形态
 * （event/data/空行三段、以两个换行收尾），并以 >4KB 载荷确认行缓冲
 * 不截断；LSan 由 sanitizer 腿覆盖 emit_sse_line 的 strdup 所有权。
 */

#include "../standards/mcp/src/mcp_v1_adapter_internal.h"

#include <stdio.h>
#include <string.h>

static int tests_failed = 0;

#define CHECK(cond, msg)                          \
    do {                                          \
        if (!(cond)) {                            \
            printf("FAIL: %s\n", msg);            \
            tests_failed++;                       \
            return 1;                             \
        }                                         \
    } while (0)

typedef struct {
    char buf[8192];
    size_t len;
} frame_t;

static void collect(const mcp_stream_event_t *event, void *user_data)
{
    frame_t *frame = (frame_t *)user_data;

    if (!event || !event->event_data) {
        return;
    }
    size_t n = strlen(event->event_data);
    if (frame->len + n >= sizeof(frame->buf)) {
        n = sizeof(frame->buf) - 1 - frame->len;
    }
    memcpy(frame->buf + frame->len, event->event_data, n);
    frame->len += n;
    frame->buf[frame->len] = '\0';
}

static int check_framing(void)
{
    frame_t frame;
    static const char want[] = "event: content\ndata: {\"ok\":true}\n\n";

    memset(&frame, 0, sizeof(frame));
    CHECK(emit_sse_event(collect, &frame, "content", "{\"ok\":true}") == 0,
          "emit should succeed");
    printf("  framing: [%s]\n", frame.buf);
    CHECK(strcmp(frame.buf, want) == 0, "frame must be event/data/blank trio");
    CHECK(frame.len == sizeof(want) - 1, "no comment line may be emitted");
    return 0;
}

static int check_large(void)
{
    char payload[4200];
    frame_t frame;

    payload[0] = '"';
    memset(payload + 1, 'x', sizeof(payload) - 3);
    payload[sizeof(payload) - 2] = '"';
    payload[sizeof(payload) - 1] = '\0';

    memset(&frame, 0, sizeof(frame));
    CHECK(emit_sse_event(collect, &frame, "content", payload) == 0,
          "emit should succeed");
    printf("  large: emitted=%zu payload=%zu\n", frame.len, strlen(payload));

    CHECK(frame.len == strlen(payload) + strlen("event: content\n") +
                              strlen("data: ") + 2,
          "payload must be forwarded without truncation");
    CHECK(strncmp(frame.buf, "event: content\n", 15) == 0, "event line intact");
    CHECK(strcmp(frame.buf + frame.len - 2, "\n\n") == 0, "frame ends blank");
    return 0;
}

static int check_no_cb(void)
{
    CHECK(emit_sse_event(NULL, NULL, "content", "{}") == 0,
          "null callback must be a no-op");
    emit_sse_line(NULL, NULL, "data", "{}");
    return 0;
}

int main(void)
{
    if (check_framing() != 0 || check_large() != 0 || check_no_cb() != 0) {
        printf("mcp stream: FAILED (%d)\n", tests_failed);
        return 1;
    }
    printf("mcp stream: all checks passed\n");
    return 0;
}
