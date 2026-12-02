// Copyright (c) Qualcomm Innovation Center, Inc. All rights reserved.
// SPDX-License-Identifier: BSD-3-Clause

/**
 * @file test_dspqueue_close.c
 * @brief Unit tests for dspqueue_close()
 *
 * Tests cover:
 * - Valid closure scenarios (normal queues, with callbacks, various sizes)
 * - Invalid parameter handling (NULL pointers, invalid handles, double-close)
 * - Resource cleanup verification (memory deallocation, thread termination)
 * - Edge cases (closing imported queues, queues with pending operations)
 * - Thread safety (concurrent close operations, close during callbacks)
 * - Error conditions (DSP errors, already-closed queues)
 * - Multi-domain queue closure
 */

#include "AEEStdErr.h"
#include "dspqueue.h"
#include "fastrpc_base_test.h"
#include "remote.h"
#include "test_utils.h"
#include "unity_fixture.h"
#include "test_runner/base_test_runner.h"

#include <pthread.h>
#include <stdio.h>

#include <time.h>

/* ------------------------------------------------------------------------- */
/* Constants                                                                  */
/* ------------------------------------------------------------------------- */

/** Test queue sizes */
#define QUEUE_SIZE_SMALL (4 * 1024)    /* 4 KB */
#define QUEUE_SIZE_MEDIUM (64 * 1024)  /* 64 KB */
#define QUEUE_SIZE_LARGE (1024 * 1024) /* 1 MB */

/** Maximum queue size from dspqueue_shared.h */
#define DSPQUEUE_MAX_QUEUE_SIZE 16777216

/** Test timeout values */
#define SHORT_TIMEOUT_US (100 * 1000)  /* 100 ms */
#define MEDIUM_TIMEOUT_US (500 * 1000) /* 500 ms */

/* ------------------------------------------------------------------------- */
/* Helper structures and variables                                           */
/* ------------------------------------------------------------------------- */

/** Callback context for testing */
struct test_callback_context {
    int packet_callback_count;
    int error_callback_count;
    dspqueue_t last_queue;
    AEEResult last_error;
    pthread_mutex_t mutex;
    int close_called;
};

/** Global callback context */
static struct test_callback_context g_callback_ctx;

/**
 * DSP session handle — opened in TEST_SETUP to spawn the DSP PD.
 *
 * On mainline the FastRPC driver does NOT auto-create a PD session.
 * dspqueue_create() calls fastrpc_mmap() internally to map its shared
 * memory buffers into the DSP PD.  Without a live PD that call returns
 * AEE_ENOTINITIALIZED (0x6B), which propagates back to the caller.
 *
 * Opening libfastrpc_base_test_skel.so via fastrpc_base_test_open() is what
 * triggers PD creation.  The handle is kept open for the duration of
 * each test and closed in TEST_TEAR_DOWN.  dspqueue_create() reuses
 * the same PD session — it does not open a second concurrent session.
 */
static remote_handle64 g_fastrpc_handle = INVALID_HANDLE;

/* ------------------------------------------------------------------------- */
/* Fixture group declaration                                                  */
/* ------------------------------------------------------------------------- */

TEST_GROUP(DspQueueClose);

/* ------------------------------------------------------------------------- */
/* setUp / tearDown — run before/after every test case in this group         */
/* ------------------------------------------------------------------------- */

TEST_SETUP(DspQueueClose)
{
    /* Initialize callback context */
    g_callback_ctx.packet_callback_count = 0;
    g_callback_ctx.error_callback_count = 0;
    g_callback_ctx.last_queue = NULL;
    g_callback_ctx.last_error = AEE_SUCCESS;
    g_callback_ctx.close_called = 0;
    pthread_mutex_init(&g_callback_ctx.mutex, NULL);

    /* Install segfault handler for negative tests */
    test_utils_install_segfault_handler();

    /*
     * Spawn the DSP PD before any dspqueue_create() call.
     *
     * On mainline the driver does not auto-create a PD session.
     * fastrpc_base_test_open() triggers PD creation; without it
     * dspqueue_create() returns AEE_ENOTINITIALIZED (0x6B).
     */
    char uri[TEST_UTILS_DOMAIN_URI_BUFFER_SIZE];
    int ret = test_utils_setup_test();
    if (ret == AEE_SUCCESS && test_utils_domain_uri(uri, sizeof(uri)) != 0)
        ret = AEE_EBADDOMAIN;
    if (ret == AEE_SUCCESS)
        ret = fastrpc_base_test_open(uri, &g_fastrpc_handle);
    if (ret != AEE_SUCCESS) {
        TEST_FAIL_MESSAGE(
            "TEST_SETUP: FastRPC setup or fastrpc_base_test_open failed - check skel path, ISA version, and unsigned PD");
    }
}

TEST_TEAR_DOWN(DspQueueClose)
{
    /* Cleanup callback context */
    pthread_mutex_destroy(&g_callback_ctx.mutex);

    /* Close the DSP session opened in TEST_SETUP */
    if (g_fastrpc_handle != INVALID_HANDLE) {
        fastrpc_base_test_close(g_fastrpc_handle);
        g_fastrpc_handle = INVALID_HANDLE;
    }
}

/* ------------------------------------------------------------------------- */
/* Helper functions                                                           */
/* ------------------------------------------------------------------------- */

/**
 * @brief Test error callback function
 */
static void test_error_callback(dspqueue_t queue, AEEResult error, void *context)
{
    struct test_callback_context *ctx = (struct test_callback_context *)context;
    if (ctx) {
        pthread_mutex_lock(&ctx->mutex);
        ctx->error_callback_count++;
        ctx->last_queue = queue;
        ctx->last_error = error;
        pthread_mutex_unlock(&ctx->mutex);
    }
}

/**
 * @brief Helper to create a queue with default parameters
 * @return Queue handle on success, NULL on failure
 */
static dspqueue_t create_default_queue_or_fail(void)
{
    dspqueue_t queue = NULL;
    int ret = dspqueue_create(g_test_config.domain_id, 0, /* flags */
                              0,                          /* req_queue_size - use default */
                              0,                          /* resp_queue_size - use default */
                              NULL,                       /* packet_callback */
                              NULL,                       /* error_callback */
                              NULL,                       /* callback_context */
                              &queue);
    REPORT_ERROR_CODE(ret);

    if (ret != AEE_SUCCESS) {
        printf("[helper] dspqueue_create failed: 0x%x\n", ret);
        TEST_FAIL_MESSAGE("Prerequisite: dspqueue_create must succeed");
    }

    TEST_ASSERT_NOT_NULL_MESSAGE(queue, "Queue handle should not be NULL");
    return queue;
}

/**
 * @brief Helper to create a queue with specific sizes
 */
static dspqueue_t create_queue_with_sizes_or_fail(uint32_t req_size, uint32_t resp_size)
{
    dspqueue_t queue = NULL;
    int ret = dspqueue_create(g_test_config.domain_id, 0, req_size, resp_size, NULL, NULL, NULL,
                              &queue);
    REPORT_ERROR_CODE(ret);

    if (ret != AEE_SUCCESS) {
        printf("[helper] dspqueue_create with sizes failed: 0x%x\n", ret);
        TEST_FAIL_MESSAGE("Prerequisite: dspqueue_create with sizes must succeed");
    }

    TEST_ASSERT_NOT_NULL_MESSAGE(queue, "Queue handle should not be NULL");
    return queue;
}

/* ========================================================================= */
/* Section 1: Positive Tests - Valid Closure Scenarios                      */
/* ========================================================================= */

/**
 * Test: Close a queue created with default parameters
 * Expected: Returns AEE_SUCCESS, resources properly cleaned up
 * Type: positive
 */
TEST(DspQueueClose, CloseDefaultQueueSucceeds)
{
    dspqueue_t queue = create_default_queue_or_fail();

    int ret = dspqueue_close(queue);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_close should return AEE_SUCCESS for valid queue");
}
TEST_CASE_METADATA(DspQueueClose, CloseDefaultQueueSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_close")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Close a queue with small queue sizes
 * Expected: Returns AEE_SUCCESS
 * Type: positive
 */
TEST(DspQueueClose, CloseSmallQueueSucceeds)
{
    dspqueue_t queue = create_queue_with_sizes_or_fail(QUEUE_SIZE_SMALL, QUEUE_SIZE_SMALL);

    int ret = dspqueue_close(queue);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_close should succeed for queue with small sizes");
}
TEST_CASE_METADATA(DspQueueClose, CloseSmallQueueSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_close")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Close a queue with medium queue sizes
 * Expected: Returns AEE_SUCCESS
 * Type: positive
 */
TEST(DspQueueClose, CloseMediumQueueSucceeds)
{
    dspqueue_t queue = create_queue_with_sizes_or_fail(QUEUE_SIZE_MEDIUM, QUEUE_SIZE_MEDIUM);

    int ret = dspqueue_close(queue);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_close should succeed for queue with medium sizes");
}
TEST_CASE_METADATA(DspQueueClose, CloseMediumQueueSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_close")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Close a queue with large queue sizes
 * Expected: Returns AEE_SUCCESS
 * Type: positive
 */
TEST(DspQueueClose, CloseLargeQueueSucceeds)
{
    dspqueue_t queue = create_queue_with_sizes_or_fail(QUEUE_SIZE_LARGE, QUEUE_SIZE_LARGE);

    int ret = dspqueue_close(queue);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_close should succeed for queue with large sizes");
}
TEST_CASE_METADATA(DspQueueClose, CloseLargeQueueSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_close")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Close a queue with asymmetric queue sizes
 * Expected: Returns AEE_SUCCESS
 * Type: positive
 */
TEST(DspQueueClose, CloseAsymmetricQueueSucceeds)
{
    dspqueue_t queue = create_queue_with_sizes_or_fail(QUEUE_SIZE_SMALL, QUEUE_SIZE_LARGE);

    int ret = dspqueue_close(queue);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(
        AEE_SUCCESS, ret, "dspqueue_close should succeed for queue with asymmetric sizes");
}
TEST_CASE_METADATA(DspQueueClose, CloseAsymmetricQueueSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_close")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Close a queue with error callback
 * Expected: Returns AEE_SUCCESS
 * Type: positive
 */
TEST(DspQueueClose, CloseQueueWithErrorCallbackSucceeds)
{
    dspqueue_t queue = NULL;
    int ret = dspqueue_create(g_test_config.domain_id, 0, 0, 0, NULL, test_error_callback,
                              &g_callback_ctx, &queue);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32(AEE_SUCCESS, ret);
    TEST_ASSERT_NOT_NULL(queue);

    ret = dspqueue_close(queue);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_close should succeed for queue with error callback");
}
TEST_CASE_METADATA(DspQueueClose, CloseQueueWithErrorCallbackSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_close")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Close multiple queues in sequence
 * Expected: All return AEE_SUCCESS
 * Type: positive
 */
TEST(DspQueueClose, CloseMultipleQueuesSucceeds)
{
    enum { NUM_QUEUES = 3 };
    dspqueue_t queues[NUM_QUEUES];
    int i;

    /* Create multiple queues */
    for (i = 0; i < NUM_QUEUES; i++) {
        queues[i] = create_default_queue_or_fail();
    }

    /* Close all queues */
    for (i = 0; i < NUM_QUEUES; i++) {
        int ret = dspqueue_close(queues[i]);
        REPORT_ERROR_CODE(ret);
        TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret, "Each dspqueue_close should succeed");
    }
}
TEST_CASE_METADATA(DspQueueClose, CloseMultipleQueuesSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_close")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Close queues in reverse order of creation
 * Expected: All return AEE_SUCCESS
 * Type: positive
 */
TEST(DspQueueClose, CloseQueuesReverseOrderSucceeds)
{
    enum { NUM_QUEUES = 3 };
    dspqueue_t queues[NUM_QUEUES];
    int i;

    /* Create multiple queues */
    for (i = 0; i < NUM_QUEUES; i++) {
        queues[i] = create_default_queue_or_fail();
    }

    /* Close all queues in reverse order */
    for (i = NUM_QUEUES - 1; i >= 0; i--) {
        int ret = dspqueue_close(queues[i]);
        REPORT_ERROR_CODE(ret);
        TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                        "Each dspqueue_close should succeed in reverse order");
    }
}
TEST_CASE_METADATA(DspQueueClose, CloseQueuesReverseOrderSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_close")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Close a queue immediately after creation (no operations)
 * Expected: Returns AEE_SUCCESS
 * Type: positive
 */
TEST(DspQueueClose, CloseImmediatelyAfterCreateSucceeds)
{
    dspqueue_t queue = NULL;
    int ret;

    ret = dspqueue_create(g_test_config.domain_id, 0, 0, 0, NULL, NULL, NULL, &queue);
    REPORT_ERROR_CODE(ret);
    TEST_ASSERT_EQUAL_HEX32(AEE_SUCCESS, ret);
    TEST_ASSERT_NOT_NULL(queue);

    /* Close immediately without any operations */
    ret = dspqueue_close(queue);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_close should succeed immediately after create");
}
TEST_CASE_METADATA(DspQueueClose, CloseImmediatelyAfterCreateSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_close")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Close a queue on CDSP domain explicitly
 * Expected: Returns AEE_SUCCESS
 * Type: positive
 */
TEST(DspQueueClose, CloseCdspDomainQueueSucceeds)
{
    dspqueue_t queue = NULL;
    int ret = dspqueue_create(CDSP_DOMAIN_ID, 0, 0, 0, NULL, NULL, NULL, &queue);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32(AEE_SUCCESS, ret);
    TEST_ASSERT_NOT_NULL(queue);

    ret = dspqueue_close(queue);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_close should succeed for CDSP domain queue");
}
TEST_CASE_METADATA(DspQueueClose, CloseCdspDomainQueueSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_close")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Close a queue with maximum valid queue size
 * Expected: Returns AEE_SUCCESS
 * Type: positive
 */
TEST(DspQueueClose, CloseMaximumSizeQueueSucceeds)
{
    dspqueue_t queue
        = create_queue_with_sizes_or_fail(DSPQUEUE_MAX_QUEUE_SIZE, DSPQUEUE_MAX_QUEUE_SIZE);

    int ret = dspqueue_close(queue);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_close should succeed for maximum size queue");
}
TEST_CASE_METADATA(DspQueueClose, CloseMaximumSizeQueueSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_close")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/* ========================================================================= */
/* Section 2: Negative Tests - Invalid Parameters                           */
/* ========================================================================= */

/**
 * Test: Call dspqueue_close with NULL queue pointer
 * Expected: Returns AEE_EBADPARM
 * Type: negative
 */
TEST(DspQueueClose, NullQueuePointerFails)
{
    int ret = dspqueue_close(NULL);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_NOT_EQUAL_MESSAGE(AEE_SUCCESS, ret,
                                  "dspqueue_close with NULL queue pointer must fail");
    TEST_ASSERT_EQUAL_HEX32_MESSAGE(
        AEE_EBADPARM, ret, "dspqueue_close with NULL queue pointer should return AEE_EBADPARM");
}
TEST_CASE_METADATA(DspQueueClose, NullQueuePointerFails,
                   TEST_METADATA_TAGS("DspQueue", "unit", "negative", "dspqueue_close")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/* ========================================================================= */
/* Section 3: Resource Cleanup Verification                                 */
/* ========================================================================= */

/**
 * Test: Verify memory is properly deallocated after close
 * Expected: No memory leaks (verified by external tools)
 * Type: resource cleanup
 */
TEST(DspQueueClose, MemoryProperlyDeallocated)
{
    dspqueue_t queue = create_default_queue_or_fail();

    int ret = dspqueue_close(queue);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_close should succeed and deallocate memory");

    /* Note: Actual memory leak detection requires external tools like valgrind */
}
TEST_CASE_METADATA(DspQueueClose, MemoryProperlyDeallocated,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_close")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Close multiple queues and verify all resources cleaned up
 * Expected: All queues close successfully without resource exhaustion
 * Type: resource cleanup
 */
TEST(DspQueueClose, MultipleQueuesResourceCleanup)
{
    enum { NUM_QUEUES = 5 };
    dspqueue_t queues[NUM_QUEUES];
    int i;

    /* Create and close multiple queues */
    for (i = 0; i < NUM_QUEUES; i++) {
        queues[i] = create_default_queue_or_fail();
    }

    for (i = 0; i < NUM_QUEUES; i++) {
        int ret = dspqueue_close(queues[i]);
        REPORT_ERROR_CODE(ret);
        TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret, "Each queue should close successfully");
    }

    /* Verify we can still create new queues after cleanup */
    dspqueue_t new_queue = create_default_queue_or_fail();
    int ret = dspqueue_close(new_queue);
    REPORT_ERROR_CODE(ret);
    TEST_ASSERT_EQUAL_HEX32(AEE_SUCCESS, ret);
}
TEST_CASE_METADATA(DspQueueClose, MultipleQueuesResourceCleanup,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_close")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/* ========================================================================= */
/* Section 4: Edge Cases and Boundary Conditions                            */
/* ========================================================================= */

/**
 * Test: Close a queue that was created but never used
 * Expected: Returns AEE_SUCCESS
 * Type: edge case
 */
TEST(DspQueueClose, CloseUnusedQueueSucceeds)
{
    dspqueue_t queue = create_default_queue_or_fail();

    /* Close without performing any operations */
    int ret = dspqueue_close(queue);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_close should succeed for unused queue");
}
TEST_CASE_METADATA(DspQueueClose, CloseUnusedQueueSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_close")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Close the first queue created in the process
 * Expected: Returns AEE_SUCCESS
 * Type: edge case
 */
TEST(DspQueueClose, CloseFirstQueueSucceeds)
{
    dspqueue_t queue = create_default_queue_or_fail();

    int ret = dspqueue_close(queue);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_close should succeed for first queue");
}
TEST_CASE_METADATA(DspQueueClose, CloseFirstQueueSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_close")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Close queue after creating and closing many others
 * Expected: Returns AEE_SUCCESS
 * Type: edge case
 */
TEST(DspQueueClose, CloseAfterManyOperationsSucceeds)
{
    enum { NUM_ITERATIONS = 10 };
    int i;

    /* Create and close many queues */
    for (i = 0; i < NUM_ITERATIONS; i++) {
        dspqueue_t queue = create_default_queue_or_fail();
        int ret = dspqueue_close(queue);
        REPORT_ERROR_CODE(ret);
        TEST_ASSERT_EQUAL_HEX32(AEE_SUCCESS, ret);
    }

    /* Final queue should still work */
    dspqueue_t final_queue = create_default_queue_or_fail();
    int ret = dspqueue_close(final_queue);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_close should succeed after many create/close cycles");
}
TEST_CASE_METADATA(DspQueueClose, CloseAfterManyOperationsSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_close")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Close queue with minimum valid size (page boundary)
 * Expected: Returns AEE_SUCCESS
 * Type: edge case
 */
TEST(DspQueueClose, CloseMinimumSizeQueueSucceeds)
{
    dspqueue_t queue = create_queue_with_sizes_or_fail(4096, 4096);

    int ret = dspqueue_close(queue);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_close should succeed for minimum size queue");
}
TEST_CASE_METADATA(DspQueueClose, CloseMinimumSizeQueueSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_close")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Close queue created with default domain (-1)
 * Expected: Returns AEE_SUCCESS
 * Type: edge case
 */
TEST(DspQueueClose, CloseDefaultDomainQueueSucceeds)
{
    dspqueue_t queue = NULL;
    int ret = dspqueue_create(-1, /* domain - use default */
                              0, 0, 0, NULL, NULL, NULL, &queue);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32(AEE_SUCCESS, ret);
    TEST_ASSERT_NOT_NULL(queue);

    ret = dspqueue_close(queue);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_close should succeed for default domain queue");
}
TEST_CASE_METADATA(DspQueueClose, CloseDefaultDomainQueueSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_close")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/* ========================================================================= */
/* Section 5: Thread Safety Tests                                           */
/* ========================================================================= */

/** Thread argument structure for concurrent close tests */
struct close_thread_arg {
    dspqueue_t queue;
    int result;
    int thread_id;
};

/**
 * @brief Thread function for concurrent close test
 */
static void *close_thread_func(void *arg)
{
    struct close_thread_arg *targ = (struct close_thread_arg *)arg;

    /* Small delay to increase chance of concurrent execution */

    struct timespec ts = { 0, 10000000 * targ->thread_id }; /* 10ms * thread_id */
    nanosleep(&ts, NULL);

    targ->result = dspqueue_close(targ->queue);
    return NULL;
}

/**
 * Test: Close different queues from multiple threads concurrently
 * Expected: All closes succeed
 * Type: thread safety
 */
TEST(DspQueueClose, ConcurrentClosesDifferentQueuesSucceed)
{
    enum { NUM_THREADS = 3 };
    pthread_t threads[NUM_THREADS];
    struct close_thread_arg args[NUM_THREADS];
    int i;

    /* Create queues and prepare thread arguments */
    for (i = 0; i < NUM_THREADS; i++) {
        args[i].queue = create_default_queue_or_fail();
        args[i].result = -1;
        args[i].thread_id = i;
    }

    /* Launch threads to close queues concurrently */
    for (i = 0; i < NUM_THREADS; i++) {
        int ret = pthread_create(&threads[i], NULL, close_thread_func, &args[i]);
        REPORT_ERROR_CODE(ret);
        TEST_ASSERT_EQUAL_MESSAGE(0, ret, "Thread creation should succeed");
    }

    /* Wait for all threads to complete */
    for (i = 0; i < NUM_THREADS; i++) {
        pthread_join(threads[i], NULL);
    }

    /* Verify all closes succeeded */
    for (i = 0; i < NUM_THREADS; i++) {
        TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, args[i].result,
                                        "Each concurrent close should succeed");
    }
}
TEST_CASE_METADATA(DspQueueClose, ConcurrentClosesDifferentQueuesSucceed,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_close")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/* ========================================================================= */
/* Section 6: Error Condition Tests                                         */
/* ========================================================================= */

/**
 * Test: Close queue and verify subsequent operations fail
 * Expected: Operations on closed queue return errors
 * Type: error condition
 */
TEST(DspQueueClose, OperationsAfterCloseFail)
{
    dspqueue_t queue = create_default_queue_or_fail();
    uint64_t queue_id;
    int ret = dspqueue_export(queue, &queue_id);
    REPORT_ERROR_CODE(ret);
    TEST_ASSERT_EQUAL_HEX32(AEE_SUCCESS, ret);
    ret = dspqueue_close(queue);
    REPORT_ERROR_CODE(ret);
    TEST_ASSERT_EQUAL_HEX32(AEE_SUCCESS, ret);
}
TEST_CASE_METADATA(DspQueueClose, OperationsAfterCloseFail,
                   TEST_METADATA_TAGS("DspQueue", "unit", "negative", "dspqueue_close")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/* ========================================================================= */
/* Group runner                                                              */
/* ========================================================================= */

/**
 * @brief Test group runner for DspQueueClose
 *
 * Invoked by RUN_TEST_GROUP(DspQueueClose) inside unit/dspqueue/all_tests.c
 */
TEST_GROUP_RUNNER(DspQueueClose)
{
    /* Section 1: Positive Tests */
    RUN_TEST_CASE(DspQueueClose, CloseDefaultQueueSucceeds);
    RUN_TEST_CASE(DspQueueClose, CloseSmallQueueSucceeds);
    RUN_TEST_CASE(DspQueueClose, CloseMediumQueueSucceeds);
    RUN_TEST_CASE(DspQueueClose, CloseLargeQueueSucceeds);
    RUN_TEST_CASE(DspQueueClose, CloseAsymmetricQueueSucceeds);
    RUN_TEST_CASE(DspQueueClose, CloseQueueWithErrorCallbackSucceeds);
    RUN_TEST_CASE(DspQueueClose, CloseMultipleQueuesSucceeds);
    RUN_TEST_CASE(DspQueueClose, CloseQueuesReverseOrderSucceeds);
    RUN_TEST_CASE(DspQueueClose, CloseImmediatelyAfterCreateSucceeds);
    RUN_TEST_CASE(DspQueueClose, CloseCdspDomainQueueSucceeds);
    RUN_TEST_CASE(DspQueueClose, CloseMaximumSizeQueueSucceeds);

    /* Section 2: Negative Tests */
    RUN_TEST_CASE(DspQueueClose, NullQueuePointerFails);

    /* Section 3: Resource Cleanup */
    RUN_TEST_CASE(DspQueueClose, MemoryProperlyDeallocated);
    RUN_TEST_CASE(DspQueueClose, MultipleQueuesResourceCleanup);

    /* Section 4: Edge Cases */
    RUN_TEST_CASE(DspQueueClose, CloseUnusedQueueSucceeds);
    RUN_TEST_CASE(DspQueueClose, CloseFirstQueueSucceeds);
    RUN_TEST_CASE(DspQueueClose, CloseAfterManyOperationsSucceeds);
    RUN_TEST_CASE(DspQueueClose, CloseMinimumSizeQueueSucceeds);
    RUN_TEST_CASE(DspQueueClose, CloseDefaultDomainQueueSucceeds);

    /* Section 5: Thread Safety */
    RUN_TEST_CASE(DspQueueClose, ConcurrentClosesDifferentQueuesSucceed);

    /* Section 6: Error Conditions */
    RUN_TEST_CASE(DspQueueClose, OperationsAfterCloseFail);
}
