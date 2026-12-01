// Copyright (c) Qualcomm Innovation Center, Inc. All rights reserved.
// SPDX-License-Identifier: BSD-3-Clause

/*
 * fastrpc_base_test_imp.c - DSP-side implementation of the fastrpc_base_test interface.
 *
 * The QAIC-generated skeleton dispatches handle lifecycle calls, the
 * calculator and HAP sample operations, and the dspqueue echo service used by
 * the dspqueue unit and feature suites.
 */

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "AEEStdErr.h"
#include "HAP_farf.h"
#include "dspqueue.h"
#include "fastrpc_base_test.h"

#define MAX_FASTRPC_BASE_TEST_HANDLES 8
#define FARF_RUNTIME_LOGGING_MASK 0x1f

/* Each set bit marks an allocated slot. Handles are slot indices plus one,
 * reserving zero as the invalid/uninitialized handle. This protects slot
 * allocation and release, but does not wait for calls already using a handle
 * when it is closed. */
static _Atomic uint32_t g_handle_bitmap;

/* dspqueue message types shared with the CPU-side dspqueue suites. */
#define MSG_ECHO 1
#define MSG_ECHO_RESP 2
#define MSG_BYTE_SQUARE 3
#define MSG_BYTE_SQUARE_RESP 4

#define DSPQUEUE_MAX_MESSAGE_SIZE 8
#define DSPQUEUE_MAX_PACKET_BUFFERS 2

/* Per-handle dspqueue state, indexed by handle slot. */
struct dspqueue_ctx {
    dspqueue_t queue;      /* non-NULL while dspqueue_start is active */
    uint64_t process_time; /* bytes processed by MSG_BYTE_SQUARE packets */
};

static struct dspqueue_ctx g_dspqueue_ctx[MAX_FASTRPC_BASE_TEST_HANDLES];

static int slot_for_handle(remote_handle64 h, unsigned int *slot)
{
    if (h == 0 || h > MAX_FASTRPC_BASE_TEST_HANDLES)
        return 0;

    *slot = (unsigned int)(h - 1);
    return 1;
}

static int handle_is_valid(remote_handle64 h)
{
    unsigned int slot;

    if (!slot_for_handle(h, &slot))
        return 0;

    return (atomic_load(&g_handle_bitmap) & (1u << slot)) != 0;
}

static struct dspqueue_ctx *dspqueue_ctx_from_handle(remote_handle64 h)
{
    unsigned int slot;

    if (!handle_is_valid(h) || !slot_for_handle(h, &slot))
        return NULL;

    return &g_dspqueue_ctx[slot];
}

/* Closes a queue left open on a slot, e.g. by a test that aborted before
 * calling dspqueue_stop(). */
static void dspqueue_ctx_reset(struct dspqueue_ctx *c, const char *caller)
{
    if (c->queue != NULL) {
        FARF(ERROR, "%s: dspqueue still open, force closing", caller);
        (void)dspqueue_close(c->queue);
        c->queue = NULL;
    }
    c->process_time = 0;
}

int fastrpc_base_test_open(const char *uri, remote_handle64 *h)
{
    (void)uri;

    if (h == NULL)
        return AEE_EBADPARM;

    int ret = HAP_setFARFRuntimeLoggingParams(FARF_RUNTIME_LOGGING_MASK, NULL, 0);
    if (ret != AEE_SUCCESS)
        return ret;

    uint32_t observed = atomic_load(&g_handle_bitmap);
    for (;;) {
        unsigned int slot;
        uint32_t desired;

        for (slot = 0; slot < MAX_FASTRPC_BASE_TEST_HANDLES; slot++) {
            if (!(observed & (1u << slot)))
                break;
        }
        if (slot == MAX_FASTRPC_BASE_TEST_HANDLES)
            return AEE_ENOMEMORY;

        desired = observed | (1u << slot);
        if (atomic_compare_exchange_weak(&g_handle_bitmap, &observed, desired)) {
            dspqueue_ctx_reset(&g_dspqueue_ctx[slot], "fastrpc_base_test_open");
            *h = (remote_handle64)(slot + 1);
            return AEE_SUCCESS;
        }
    }
}

int fastrpc_base_test_close(remote_handle64 h)
{
    unsigned int slot;
    uint32_t mask, previous;

    if (!slot_for_handle(h, &slot))
        return AEE_EBADPARM;

    if (handle_is_valid(h))
        dspqueue_ctx_reset(&g_dspqueue_ctx[slot], "fastrpc_base_test_close");

    mask = 1u << slot;
    previous = atomic_fetch_and(&g_handle_bitmap, ~mask);
    if (!(previous & mask))
        return AEE_EBADPARM;

    return AEE_SUCCESS;
}

int fastrpc_base_test_calculator_sum(remote_handle64 h, const int *values, int values_len,
                                int64_t *result)
{
    int64_t sum = 0;

    if (!handle_is_valid(h) || values == NULL || result == NULL || values_len <= 0)
        return AEE_EBADPARM;

    for (int i = 0; i < values_len; i++)
        sum += values[i];
    *result = sum;
    return AEE_SUCCESS;
}

int fastrpc_base_test_calculator_max(remote_handle64 h, const int *values, int values_len,
                                int *result)
{
    if (!handle_is_valid(h) || values == NULL || result == NULL || values_len <= 0)
        return AEE_EBADPARM;

    *result = values[0];
    for (int i = 1; i < values_len; i++) {
        if (values[i] > *result)
            *result = values[i];
    }
    return AEE_SUCCESS;
}

int fastrpc_base_test_hap_example_farf_runtime(remote_handle64 h, int enable)
{
    int ret;

    if (!handle_is_valid(h))
        return AEE_EBADPARM;

    ret = HAP_setFARFRuntimeLoggingParams(enable ? FARF_RUNTIME_LOGGING_MASK : 0, NULL, 0);
    if (ret != AEE_SUCCESS)
        return ret;

    FARF(RUNTIME_LOW, "FARF low logging %s", enable ? "enabled" : "disabled");
    FARF(RUNTIME_MEDIUM, "FARF medium logging %s", enable ? "enabled" : "disabled");
    FARF(RUNTIME_HIGH, "FARF high logging %s", enable ? "enabled" : "disabled");
    FARF(RUNTIME_ERROR, "FARF error logging %s", enable ? "enabled" : "disabled");
    return AEE_SUCCESS;
}

static void byte_square(const uint8_t *in, uint8_t *out, size_t n)
{
    while (n--) {
        uint8_t v = *in++;
        *out++ = (uint8_t)(v * v);
    }
}

static void dspqueue_error_cb(dspqueue_t queue, AEEResult error, void *context)
{
    (void)queue;
    (void)context;
    FARF(ERROR, "dspqueue error callback: 0x%08x", (unsigned)error);
}

/* Drains all available packets in one invocation. */
static void dspqueue_packet_cb(dspqueue_t queue, AEEResult error, void *context)
{
    struct dspqueue_ctx *c = (struct dspqueue_ctx *)context;
    int err;

    (void)error;

    for (;;) {
        uint32_t msg[DSPQUEUE_MAX_MESSAGE_SIZE / 4];
        uint32_t resp_msg[DSPQUEUE_MAX_MESSAGE_SIZE / 4];
        uint32_t flags, msg_length, num_bufs;
        struct dspqueue_buffer bufs[DSPQUEUE_MAX_PACKET_BUFFERS];
        struct dspqueue_buffer resp_bufs[DSPQUEUE_MAX_PACKET_BUFFERS];
        uint32_t len, early_limit;

        err = dspqueue_read_noblock(queue, &flags, DSPQUEUE_MAX_PACKET_BUFFERS, &num_bufs, bufs,
                                    sizeof(msg), &msg_length, (uint8_t *)msg);
        if (err == AEE_EWOULDBLOCK)
            return;
        if (err != AEE_SUCCESS) {
            FARF(ERROR, "dspqueue_read_noblock failed: 0x%08x", (unsigned)err);
            return;
        }
        if (msg_length < 4) {
            FARF(ERROR, "Bad message length %u", (unsigned)msg_length);
            continue;
        }

        switch (msg[0]) {
        case MSG_ECHO:
            if (msg_length != 8) {
                FARF(ERROR, "Bad echo packet");
                continue;
            }
            resp_msg[0] = MSG_ECHO_RESP;
            resp_msg[1] = msg[1];
            err = dspqueue_write(queue, 0, 0, NULL, 8, (const uint8_t *)resp_msg,
                                 DSPQUEUE_TIMEOUT_NONE);
            if (err != AEE_SUCCESS) {
                FARF(ERROR, "dspqueue_write (echo) failed: 0x%08x", (unsigned)err);
                return;
            }
            break;

        case MSG_BYTE_SQUARE:
            if (msg_length != 8 || num_bufs != 2 || bufs[0].size != bufs[1].size) {
                FARF(ERROR, "Bad byte_square packet");
                continue;
            }
            len = bufs[0].size;
            early_limit = msg[1];
            if (early_limit > len) {
                FARF(ERROR, "Bad early_limit %u > len %u", (unsigned)early_limit,
                     (unsigned)len);
                continue;
            }

            byte_square(bufs[0].ptr, bufs[1].ptr, len - early_limit);
            c->process_time += len - early_limit;

            if (early_limit > 0) {
                (void)dspqueue_write_early_wakeup_noblock(queue, 0, 0);
                byte_square((const uint8_t *)bufs[0].ptr + (len - early_limit),
                            (uint8_t *)bufs[1].ptr + (len - early_limit), early_limit);
                c->process_time += early_limit;
            }

            /* Release both buffers; flush the output for the CPU. */
            resp_msg[0] = MSG_BYTE_SQUARE_RESP;
            memset(resp_bufs, 0, sizeof(resp_bufs));
            resp_bufs[0].fd = bufs[0].fd;
            resp_bufs[0].flags = DSPQUEUE_BUFFER_FLAG_DEREF;
            resp_bufs[1].fd = bufs[1].fd;
            resp_bufs[1].flags = DSPQUEUE_BUFFER_FLAG_DEREF | DSPQUEUE_BUFFER_FLAG_FLUSH_SENDER |
                                 DSPQUEUE_BUFFER_FLAG_INVALIDATE_RECIPIENT;
            err = dspqueue_write(queue, 0, 2, resp_bufs, 4, (const uint8_t *)resp_msg,
                                 DSPQUEUE_TIMEOUT_NONE);
            if (err != AEE_SUCCESS) {
                FARF(ERROR, "dspqueue_write (byte_square resp) failed: 0x%08x", (unsigned)err);
                return;
            }
            break;

        default:
            FARF(ERROR, "Unknown message type %u", (unsigned)msg[0]);
            break;
        }
    }
}

int fastrpc_base_test_dspqueue_start(remote_handle64 h, uint64_t dsp_queue_id)
{
    struct dspqueue_ctx *c = dspqueue_ctx_from_handle(h);
    int err;

    if (!c)
        return AEE_EBADPARM;
    if (c->queue != NULL) {
        FARF(ERROR, "dspqueue_start: queue already open");
        return AEE_EITEMBUSY;
    }

    c->process_time = 0;
    err = dspqueue_import(dsp_queue_id, dspqueue_packet_cb, dspqueue_error_cb, c, &c->queue);
    if (err != AEE_SUCCESS) {
        FARF(ERROR, "dspqueue_import failed: 0x%08x", (unsigned)err);
        c->queue = NULL;
    }
    return err;
}

int fastrpc_base_test_dspqueue_write_resp(remote_handle64 h, const unsigned char *message,
                                          int message_len)
{
    struct dspqueue_ctx *c = dspqueue_ctx_from_handle(h);
    int err;

    if (!c || (message == NULL && message_len != 0) || message_len < 0)
        return AEE_EBADPARM;
    if (c->queue == NULL) {
        FARF(ERROR, "dspqueue_write_resp: queue not started");
        return AEE_EBADSTATE;
    }

    err = dspqueue_write(c->queue, 0, 0, NULL, (uint32_t)message_len, message,
                         DSPQUEUE_TIMEOUT_NONE);
    if (err != AEE_SUCCESS)
        FARF(ERROR, "dspqueue_write_resp: dspqueue_write failed: 0x%08x", (unsigned)err);
    return err;
}

int fastrpc_base_test_dspqueue_stop(remote_handle64 h, uint64_t *process_time)
{
    struct dspqueue_ctx *c = dspqueue_ctx_from_handle(h);
    int err;

    if (!c || process_time == NULL)
        return AEE_EBADPARM;
    if (c->queue == NULL) {
        FARF(ERROR, "dspqueue_stop: queue not open");
        return AEE_EBADSTATE;
    }

    /* dspqueue_close() waits for in-flight callbacks to finish. */
    err = dspqueue_close(c->queue);
    c->queue = NULL;
    if (err != AEE_SUCCESS) {
        FARF(ERROR, "dspqueue_close failed: 0x%08x", (unsigned)err);
        return err;
    }

    *process_time = c->process_time;
    return AEE_SUCCESS;
}
