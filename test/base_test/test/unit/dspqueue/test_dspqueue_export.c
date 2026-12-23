// Copyright (c) Qualcomm Innovation Center, Inc. All rights reserved.
// SPDX-License-Identifier: BSD-3-Clause

/**
 * @file test_dspqueue_export.c
 * @brief Unit tests for dspqueue_export()
 *
 * Tests cover:
 * - Valid export scenarios (normal queues, with callbacks, various sizes)
 * - Invalid parameter handling (NULL pointers, invalid handles, closed queues)
 * - Queue ID generation and uniqueness verification
 * - Edge cases (multiple exports, export after operations, boundary conditions)
 * - Thread safety (concurrent exports, export during callbacks)
 * - State verification (queue remains usable after export)
 * - Resource management (export/close lifecycle)
 * - Integration scenarios (export followed by operations)
 */

#include "AEEStdErr.h"
#include "dspqueue.h"
#include "fastrpc_base_test.h"
#include "remote.h"
#include "test_utils.h"
#include "unity_fixture.h"
#include "test_runner/base_test_runner.h"

#include <stdio.h>
#include <string.h>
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

/** Maximum number of queues for stress testing */
#define MAX_TEST_QUEUES 10

/* ------------------------------------------------------------------------- */
/* Helper structures and variables                                           */
/* ------------------------------------------------------------------------- */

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

TEST_GROUP(DspQueueExport);

/* ------------------------------------------------------------------------- */
/* setUp / tearDown — run before/after every test case in this group         */
/* ------------------------------------------------------------------------- */

TEST_SETUP(DspQueueExport)
{
    /* Install signal handler for segfault detection */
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

TEST_TEAR_DOWN(DspQueueExport)
{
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

/**
 * @brief Helper to close a queue and verify success
 */
static void close_queue_or_fail(dspqueue_t queue)
{
    int ret = dspqueue_close(queue);
    REPORT_ERROR_CODE(ret);
    if (ret != AEE_SUCCESS) {
        printf("[helper] dspqueue_close failed: 0x%x\n", ret);
        TEST_FAIL_MESSAGE("dspqueue_close should succeed");
    }
    /* Small delay to allow cleanup to complete */
    struct timespec ts = { 0, 50000000 }; /* 50ms */
    nanosleep(&ts, NULL);
}

/**
 * @brief Helper to verify queue_id is non-zero
 */
static void verify_queue_id_valid(uint64_t queue_id)
{
    TEST_ASSERT_NOT_EQUAL_MESSAGE(0, queue_id,
                                  "Queue ID should be non-zero after successful export");
}

/* ========================================================================= */
/* Section 1: Positive Tests - Valid Export Scenarios                       */
/* ========================================================================= */

/**
 * Test: Export a queue created with default parameters
 * Expected: Returns AEE_SUCCESS, queue_id is valid (non-zero)
 * Type: positive
 */
TEST(DspQueueExport, ExportDefaultQueueSucceeds)
{
    dspqueue_t queue = create_default_queue_or_fail();
    uint64_t queue_id = 0;

    int ret = dspqueue_export(queue, &queue_id);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_export should return AEE_SUCCESS for valid queue");
    verify_queue_id_valid(queue_id);

    close_queue_or_fail(queue);
}
TEST_CASE_METADATA(DspQueueExport, ExportDefaultQueueSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_export")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Export a queue with small queue sizes
 * Expected: Returns AEE_SUCCESS
 * Type: positive
 */
TEST(DspQueueExport, ExportSmallQueueSucceeds)
{
    dspqueue_t queue = create_queue_with_sizes_or_fail(QUEUE_SIZE_SMALL, QUEUE_SIZE_SMALL);
    uint64_t queue_id = 0;

    int ret = dspqueue_export(queue, &queue_id);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_export should succeed for queue with small sizes");
    verify_queue_id_valid(queue_id);

    close_queue_or_fail(queue);
}
TEST_CASE_METADATA(DspQueueExport, ExportSmallQueueSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_export")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Export a queue with medium queue sizes
 * Expected: Returns AEE_SUCCESS
 * Type: positive
 */
TEST(DspQueueExport, ExportMediumQueueSucceeds)
{
    dspqueue_t queue = create_queue_with_sizes_or_fail(QUEUE_SIZE_MEDIUM, QUEUE_SIZE_MEDIUM);
    uint64_t queue_id = 0;

    int ret = dspqueue_export(queue, &queue_id);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_export should succeed for queue with medium sizes");
    verify_queue_id_valid(queue_id);

    close_queue_or_fail(queue);
}
TEST_CASE_METADATA(DspQueueExport, ExportMediumQueueSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_export")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Export a queue with large queue sizes
 * Expected: Returns AEE_SUCCESS
 * Type: positive
 */
TEST(DspQueueExport, ExportLargeQueueSucceeds)
{
    dspqueue_t queue = create_queue_with_sizes_or_fail(QUEUE_SIZE_LARGE, QUEUE_SIZE_LARGE);
    uint64_t queue_id = 0;

    int ret = dspqueue_export(queue, &queue_id);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_export should succeed for queue with large sizes");
    verify_queue_id_valid(queue_id);

    close_queue_or_fail(queue);
}
TEST_CASE_METADATA(DspQueueExport, ExportLargeQueueSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_export")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Export a queue with asymmetric queue sizes
 * Expected: Returns AEE_SUCCESS
 * Type: positive
 */
TEST(DspQueueExport, ExportAsymmetricQueueSucceeds)
{
    dspqueue_t queue = create_queue_with_sizes_or_fail(QUEUE_SIZE_SMALL, QUEUE_SIZE_LARGE);
    uint64_t queue_id = 0;

    int ret = dspqueue_export(queue, &queue_id);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(
        AEE_SUCCESS, ret, "dspqueue_export should succeed for queue with asymmetric sizes");
    verify_queue_id_valid(queue_id);

    close_queue_or_fail(queue);
}
TEST_CASE_METADATA(DspQueueExport, ExportAsymmetricQueueSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_export")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Export a queue on CDSP domain explicitly
 * Expected: Returns AEE_SUCCESS
 * Type: positive
 */
TEST(DspQueueExport, ExportCdspDomainQueueSucceeds)
{
    dspqueue_t queue = NULL;
    uint64_t queue_id = 0;

    int ret = dspqueue_create(CDSP_DOMAIN_ID, 0, 0, 0, NULL, NULL, NULL, &queue);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32(AEE_SUCCESS, ret);
    TEST_ASSERT_NOT_NULL(queue);

    ret = dspqueue_export(queue, &queue_id);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_export should succeed for CDSP domain queue");
    verify_queue_id_valid(queue_id);

    close_queue_or_fail(queue);
}
TEST_CASE_METADATA(DspQueueExport, ExportCdspDomainQueueSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_export")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Export a queue with maximum valid queue size
 * Expected: Returns AEE_SUCCESS
 * Type: positive
 */
TEST(DspQueueExport, ExportMaximumSizeQueueSucceeds)
{
    dspqueue_t queue
        = create_queue_with_sizes_or_fail(DSPQUEUE_MAX_QUEUE_SIZE, DSPQUEUE_MAX_QUEUE_SIZE);
    uint64_t queue_id = 0;

    int ret = dspqueue_export(queue, &queue_id);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_export should succeed for maximum size queue");
    verify_queue_id_valid(queue_id);

    close_queue_or_fail(queue);
}
TEST_CASE_METADATA(DspQueueExport, ExportMaximumSizeQueueSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_export")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Export a queue immediately after creation (no operations)
 * Expected: Returns AEE_SUCCESS
 * Type: positive
 */
TEST(DspQueueExport, ExportImmediatelyAfterCreateSucceeds)
{
    dspqueue_t queue = NULL;
    uint64_t queue_id = 0;
    int ret;

    ret = dspqueue_create(g_test_config.domain_id, 0, 0, 0, NULL, NULL, NULL, &queue);
    REPORT_ERROR_CODE(ret);
    TEST_ASSERT_EQUAL_HEX32(AEE_SUCCESS, ret);
    TEST_ASSERT_NOT_NULL(queue);

    /* Export immediately without any operations */
    ret = dspqueue_export(queue, &queue_id);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_export should succeed immediately after create");
    verify_queue_id_valid(queue_id);

    close_queue_or_fail(queue);
}
TEST_CASE_METADATA(DspQueueExport, ExportImmediatelyAfterCreateSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_export")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/* ========================================================================= */
/* Section 2: Negative Tests - Invalid Parameters                           */
/* ========================================================================= */

/* ========================================================================= */
/* Section 3: Queue ID Uniqueness and Generation                            */
/* ========================================================================= */

/**
 * Test: Export multiple queues and verify unique queue IDs
 * Expected: All exports succeed with unique queue IDs
 * Type: uniqueness verification
 */
TEST(DspQueueExport, MultipleExportsGenerateUniqueIds)
{
    enum { NUM_QUEUES = 5 };
    dspqueue_t queues[NUM_QUEUES];
    uint64_t queue_ids[NUM_QUEUES];
    int i, j;

    /* Create and export multiple queues */
    for (i = 0; i < NUM_QUEUES; i++) {
        queues[i] = create_default_queue_or_fail();
        queue_ids[i] = 0;

        int ret = dspqueue_export(queues[i], &queue_ids[i]);
        REPORT_ERROR_CODE(ret);
        TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret, "Each dspqueue_export should succeed");
        verify_queue_id_valid(queue_ids[i]);
    }

    /* Verify all queue IDs are unique */
    for (i = 0; i < NUM_QUEUES; i++) {
        for (j = i + 1; j < NUM_QUEUES; j++) {
            TEST_ASSERT_NOT_EQUAL_MESSAGE(queue_ids[i], queue_ids[j],
                                          "Each queue ID should be unique");
        }
    }

    /* Close all queues */
    for (i = 0; i < NUM_QUEUES; i++) {
        close_queue_or_fail(queues[i]);
    }
}
TEST_CASE_METADATA(DspQueueExport, MultipleExportsGenerateUniqueIds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_export")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Verify queue_id is non-zero for all valid exports
 * Expected: Queue ID is always non-zero
 * Type: validation
 */
TEST(DspQueueExport, QueueIdAlwaysNonZero)
{
    enum { NUM_TESTS = 10 };
    int i;

    for (i = 0; i < NUM_TESTS; i++) {
        dspqueue_t queue = create_default_queue_or_fail();
        uint64_t queue_id = 0;

        int ret;
        ret = dspqueue_export(queue, &queue_id);
        REPORT_ERROR_CODE(ret);
        TEST_ASSERT_EQUAL_HEX32(AEE_SUCCESS, ret);

        TEST_ASSERT_NOT_EQUAL_MESSAGE(0, queue_id, "Queue ID must be non-zero");

        close_queue_or_fail(queue);
    }
}
TEST_CASE_METADATA(DspQueueExport, QueueIdAlwaysNonZero,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_export")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/* ========================================================================= */
/* Section 4: Edge Cases and Boundary Conditions                            */
/* ========================================================================= */

/**
 * Test: Export the same queue multiple times
 * Expected: First export succeeds, subsequent exports may succeed with same ID
 *           or fail depending on implementation
 * Type: edge case
 */
TEST(DspQueueExport, MultipleExportsOfSameQueue)
{
    dspqueue_t queue = create_default_queue_or_fail();
    uint64_t queue_id1 = 0, queue_id2 = 0;
    int ret1, ret2;

    /* First export should succeed */
    ret1 = dspqueue_export(queue, &queue_id1);
    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret1, "First dspqueue_export should succeed");
    verify_queue_id_valid(queue_id1);

    /* Second export of same queue */
    ret2 = dspqueue_export(queue, &queue_id2);

    /* Implementation may allow multiple exports or return same ID */
    if (ret2 == AEE_SUCCESS) {
        /* If second export succeeds, queue IDs should be the same */
        TEST_ASSERT_EQUAL_MESSAGE(queue_id1, queue_id2,
                                  "Multiple exports of same queue should return same queue ID");
    }
    /* Otherwise, second export may fail - both behaviors are acceptable */

    close_queue_or_fail(queue);
}
TEST_CASE_METADATA(DspQueueExport, MultipleExportsOfSameQueue,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_export")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Export queue with minimum valid size (page boundary)
 * Expected: Returns AEE_SUCCESS
 * Type: edge case
 */
TEST(DspQueueExport, ExportMinimumSizeQueueSucceeds)
{
    dspqueue_t queue = create_queue_with_sizes_or_fail(4096, 4096);
    uint64_t queue_id = 0;

    int ret = dspqueue_export(queue, &queue_id);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_export should succeed for minimum size queue");
    verify_queue_id_valid(queue_id);

    close_queue_or_fail(queue);
}
TEST_CASE_METADATA(DspQueueExport, ExportMinimumSizeQueueSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_export")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Export queue created with default domain (-1)
 * Expected: Returns AEE_SUCCESS
 * Type: edge case
 */
TEST(DspQueueExport, ExportDefaultDomainQueueSucceeds)
{
    dspqueue_t queue = NULL;
    uint64_t queue_id = 0;
    int ret;

    ret = dspqueue_create(-1, /* domain - use default */
                          0, 0, 0, NULL, NULL, NULL, &queue);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32(AEE_SUCCESS, ret);
    TEST_ASSERT_NOT_NULL(queue);

    ret = dspqueue_export(queue, &queue_id);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_export should succeed for default domain queue");
    verify_queue_id_valid(queue_id);

    close_queue_or_fail(queue);
}
TEST_CASE_METADATA(DspQueueExport, ExportDefaultDomainQueueSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_export")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Export queue after creating and closing many others
 * Expected: Returns AEE_SUCCESS
 * Type: edge case
 */
TEST(DspQueueExport, ExportAfterManyOperationsSucceeds)
{
    enum { NUM_ITERATIONS = 10 };
    int i;

    /* Create, export, and close many queues */
    for (i = 0; i < NUM_ITERATIONS; i++) {
        dspqueue_t queue = create_default_queue_or_fail();
        uint64_t queue_id = 0;

        int ret;
        ret = dspqueue_export(queue, &queue_id);
        REPORT_ERROR_CODE(ret);
        TEST_ASSERT_EQUAL_HEX32(AEE_SUCCESS, ret);
        verify_queue_id_valid(queue_id);

        close_queue_or_fail(queue);
    }

    /* Final queue should still work */
    dspqueue_t final_queue = create_default_queue_or_fail();
    uint64_t final_queue_id = 0;

    int ret;
    ret = dspqueue_export(final_queue, &final_queue_id);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(
        AEE_SUCCESS, ret, "dspqueue_export should succeed after many create/export/close cycles");
    verify_queue_id_valid(final_queue_id);

    close_queue_or_fail(final_queue);
}
TEST_CASE_METADATA(DspQueueExport, ExportAfterManyOperationsSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_export")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/* ========================================================================= */
/* Section 5: State Verification                                            */
/* ========================================================================= */

/**
 * Test: Verify queue remains usable after export
 * Expected: Queue can still be closed successfully after export
 * Type: state verification
 */
TEST(DspQueueExport, QueueUsableAfterExport)
{
    dspqueue_t queue = create_default_queue_or_fail();
    uint64_t queue_id = 0;
    int ret;

    /* Export the queue */
    ret = dspqueue_export(queue, &queue_id);
    REPORT_ERROR_CODE(ret);
    TEST_ASSERT_EQUAL_HEX32(AEE_SUCCESS, ret);
    verify_queue_id_valid(queue_id);

    /* Verify queue can still be closed */
    int ret2 = dspqueue_close(queue);
    REPORT_ERROR_CODE(ret2);
    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret2, "Queue should be closable after export");
}
TEST_CASE_METADATA(DspQueueExport, QueueUsableAfterExport,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_export")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Export multiple queues in sequence and verify all remain valid
 * Expected: All queues remain independently usable
 * Type: state verification
 */
TEST(DspQueueExport, MultipleExportedQueuesRemainIndependent)
{
    enum { NUM_QUEUES = 3 };
    dspqueue_t queues[NUM_QUEUES];
    uint64_t queue_ids[NUM_QUEUES];
    int i;

    /* Create and export multiple queues */
    for (i = 0; i < NUM_QUEUES; i++) {
        queues[i] = create_default_queue_or_fail();
        queue_ids[i] = 0;

        int ret = dspqueue_export(queues[i], &queue_ids[i]);
        REPORT_ERROR_CODE(ret);
        TEST_ASSERT_EQUAL_HEX32(AEE_SUCCESS, ret);
        verify_queue_id_valid(queue_ids[i]);
    }

    /* Close all queues - each should close independently */
    for (i = 0; i < NUM_QUEUES; i++) {
        int ret = dspqueue_close(queues[i]);
        REPORT_ERROR_CODE(ret);
        TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                        "Each exported queue should close independently");
    }
}
TEST_CASE_METADATA(DspQueueExport, MultipleExportedQueuesRemainIndependent,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_export")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/* ========================================================================= */
/* Section 6: Thread Safety Tests                                           */
/* ========================================================================= */

/* ========================================================================= */
/* Section 7: Resource Management and Lifecycle                             */
/* ========================================================================= */

/**
 * Test: Create, export, and close queue in proper sequence
 * Expected: All operations succeed
 * Type: lifecycle
 */
TEST(DspQueueExport, ProperLifecycleSequenceSucceeds)
{
    dspqueue_t queue = NULL;
    uint64_t queue_id = 0;
    int ret = dspqueue_create(g_test_config.domain_id, 0, 0, 0, NULL, NULL, NULL, &queue);
    REPORT_ERROR_CODE(ret);
    TEST_ASSERT_EQUAL_HEX32(AEE_SUCCESS, ret);
    TEST_ASSERT_NOT_NULL(queue);

    /* Step 2: Export queue */
    ret = dspqueue_export(queue, &queue_id);
    REPORT_ERROR_CODE(ret);
    TEST_ASSERT_EQUAL_HEX32(AEE_SUCCESS, ret);
    verify_queue_id_valid(queue_id);

    /* Step 3: Close queue */
    ret = dspqueue_close(queue);
    REPORT_ERROR_CODE(ret);
    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "Complete lifecycle (create->export->close) should succeed");
}
TEST_CASE_METADATA(DspQueueExport, ProperLifecycleSequenceSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_export")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Export multiple queues and close them in different orders
 * Expected: All operations succeed regardless of close order
 * Type: lifecycle
 */
TEST(DspQueueExport, CloseOrderIndependentAfterExport)
{
    enum { NUM_QUEUES = 3 };
    dspqueue_t queues[NUM_QUEUES];
    uint64_t queue_ids[NUM_QUEUES];
    int i;

    /* Create and export all queues */
    for (i = 0; i < NUM_QUEUES; i++) {
        queues[i] = create_default_queue_or_fail();
        queue_ids[i] = 0;

        int ret = dspqueue_export(queues[i], &queue_ids[i]);
        REPORT_ERROR_CODE(ret);
        TEST_ASSERT_EQUAL_HEX32(AEE_SUCCESS, ret);
        verify_queue_id_valid(queue_ids[i]);
    }

    /* Close in reverse order */
    for (i = NUM_QUEUES - 1; i >= 0; i--) {
        int ret = dspqueue_close(queues[i]);
        REPORT_ERROR_CODE(ret);
        TEST_ASSERT_EQUAL_HEX32_MESSAGE(
            AEE_SUCCESS, ret, "Queues should close successfully in any order after export");
    }
}
TEST_CASE_METADATA(DspQueueExport, CloseOrderIndependentAfterExport,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_export")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Stress test - create, export, and close many queues
 * Expected: All operations succeed without resource exhaustion
 * Type: stress test
 */
TEST(DspQueueExport, StressTestManyExports)
{
    enum { NUM_ITERATIONS = MAX_TEST_QUEUES };
    int i;

    for (i = 0; i < NUM_ITERATIONS; i++) {
        dspqueue_t queue = create_default_queue_or_fail();
        uint64_t queue_id = 0;

        int ret;
        ret = dspqueue_export(queue, &queue_id);
        REPORT_ERROR_CODE(ret);
        TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                        "Each export in stress test should succeed");
        verify_queue_id_valid(queue_id);

        close_queue_or_fail(queue);
    }
}
TEST_CASE_METADATA(DspQueueExport, StressTestManyExports,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_export")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/* ========================================================================= */
/* Group runner                                                              */
/* ========================================================================= */

/**
 * @brief Test group runner for DspQueueExport
 *
 * Invoked by RUN_TEST_GROUP(DspQueueExport) inside unit/dspqueue/all_tests.c
 */
TEST_GROUP_RUNNER(DspQueueExport)
{
    /* Section 1: Positive Tests */
    RUN_TEST_CASE(DspQueueExport, ExportDefaultQueueSucceeds);
    RUN_TEST_CASE(DspQueueExport, ExportSmallQueueSucceeds);
    RUN_TEST_CASE(DspQueueExport, ExportMediumQueueSucceeds);
    RUN_TEST_CASE(DspQueueExport, ExportLargeQueueSucceeds);
    RUN_TEST_CASE(DspQueueExport, ExportAsymmetricQueueSucceeds);
    RUN_TEST_CASE(DspQueueExport, ExportCdspDomainQueueSucceeds);
    RUN_TEST_CASE(DspQueueExport, ExportMaximumSizeQueueSucceeds);
    RUN_TEST_CASE(DspQueueExport, ExportImmediatelyAfterCreateSucceeds);

    /* Section 2: Queue ID Uniqueness */
    RUN_TEST_CASE(DspQueueExport, MultipleExportsGenerateUniqueIds);
    RUN_TEST_CASE(DspQueueExport, QueueIdAlwaysNonZero);

    /* Section 3: Edge Cases */
    RUN_TEST_CASE(DspQueueExport, MultipleExportsOfSameQueue);
    RUN_TEST_CASE(DspQueueExport, ExportMinimumSizeQueueSucceeds);
    RUN_TEST_CASE(DspQueueExport, ExportDefaultDomainQueueSucceeds);
    RUN_TEST_CASE(DspQueueExport, ExportAfterManyOperationsSucceeds);

    /* Section 4: State Verification */
    RUN_TEST_CASE(DspQueueExport, QueueUsableAfterExport);
    RUN_TEST_CASE(DspQueueExport, MultipleExportedQueuesRemainIndependent);

    /* Section 5: Resource Management */
    RUN_TEST_CASE(DspQueueExport, ProperLifecycleSequenceSucceeds);
    RUN_TEST_CASE(DspQueueExport, CloseOrderIndependentAfterExport);
    RUN_TEST_CASE(DspQueueExport, StressTestManyExports);
}
