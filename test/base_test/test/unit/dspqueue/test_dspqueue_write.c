// Copyright (c) Qualcomm Innovation Center, Inc. All rights reserved.
// SPDX-License-Identifier: BSD-3-Clause

/**
 * @file test_dspqueue_write.c
 * @brief Unit tests for dspqueue_write() and dspqueue_write_noblock()
 *
 * Tests cover:
 * - Valid write operations (blocking and non-blocking)
 * - Invalid parameter handling (NULL pointers, invalid handles)
 * - Message size validation
 * - Buffer reference validation
 * - Timeout parameter validation
 * - Flag validation
 * - Error conditions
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
#define QUEUE_SIZE_SMALL (4 * 1024)

/** Test timeouts */
#define SHORT_TIMEOUT_US (100 * 1000) /* 100 ms */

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

TEST_GROUP(DspQueueWrite);

/* ------------------------------------------------------------------------- */
/* setUp / tearDown                                                           */
/* ------------------------------------------------------------------------- */

TEST_SETUP(DspQueueWrite)
{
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

TEST_TEAR_DOWN(DspQueueWrite)
{
    /* No per-test teardown needed */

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
 * @brief Helper to create a queue for testing
 */
static dspqueue_t create_test_queue(void)
{
    dspqueue_t queue = NULL;
    int ret = dspqueue_create(g_test_config.domain_id, 0, QUEUE_SIZE_SMALL, QUEUE_SIZE_SMALL, NULL,
                              NULL, NULL, &queue);
    REPORT_ERROR_CODE(ret);

    if (ret != AEE_SUCCESS) {
        printf("[helper] dspqueue_create failed: 0x%x\n", ret);
        TEST_FAIL_MESSAGE("Prerequisite: dspqueue_create must succeed");
    }

    TEST_ASSERT_NOT_NULL(queue);
    return queue;
}

/**
 * @brief Helper to close a queue
 */
static void close_test_queue(dspqueue_t queue)
{
    int ret = dspqueue_close(queue);
    REPORT_ERROR_CODE(ret);
    if (ret != AEE_SUCCESS) {
        printf("[helper] dspqueue_close failed: 0x%x\n", ret);
    }
    /* Small delay for cleanup */
    struct timespec ts = { 0, 50000000 }; /* 50ms */
    nanosleep(&ts, NULL);
}

/* ========================================================================= */
/* Section 1: Positive Tests - Valid Write Operations                       */
/* ========================================================================= */

/**
 * Test: Write small message with dspqueue_write_noblock
 * Expected: Returns AEE_SUCCESS
 * Type: positive
 */
TEST(DspQueueWrite, WriteNoBlockSmallMessageSucceeds)
{
    dspqueue_t queue = create_test_queue();
    uint32_t msg = 0x12345678;

    int ret = dspqueue_write_noblock(queue, 0, 0, NULL, 4, (uint8_t *)&msg);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_write_noblock should succeed for small message");

    close_test_queue(queue);
}
TEST_CASE_METADATA(DspQueueWrite, WriteNoBlockSmallMessageSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_write")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Write with blocking call and timeout
 * Expected: Returns AEE_SUCCESS
 * Type: positive
 */
TEST(DspQueueWrite, WriteBlockingWithTimeoutSucceeds)
{
    dspqueue_t queue = create_test_queue();
    uint32_t msg = 0xABCDEF00;

    int ret = dspqueue_write(queue, 0, 0, NULL, 4, (uint8_t *)&msg, SHORT_TIMEOUT_US);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret, "dspqueue_write with timeout should succeed");

    close_test_queue(queue);
}
TEST_CASE_METADATA(DspQueueWrite, WriteBlockingWithTimeoutSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_write")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Write with DSPQUEUE_TIMEOUT_NONE (infinite timeout)
 * Expected: Returns AEE_SUCCESS
 * Type: positive
 */
TEST(DspQueueWrite, WriteWithInfiniteTimeoutSucceeds)
{
    dspqueue_t queue = create_test_queue();
    uint32_t msg = 0xDEADBEEF;

    int ret = dspqueue_write(queue, 0, 0, NULL, 4, (uint8_t *)&msg, DSPQUEUE_TIMEOUT_NONE);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_write with TIMEOUT_NONE should succeed");

    close_test_queue(queue);
}
TEST_CASE_METADATA(DspQueueWrite, WriteWithInfiniteTimeoutSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_write")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Write zero-length message
 * Expected: Returns AEE_SUCCESS (valid edge case)
 * Type: positive
 */
TEST(DspQueueWrite, WriteZeroLengthMessageSucceeds)
{
    dspqueue_t queue = create_test_queue();

    int ret = dspqueue_write_noblock(queue, 0, 0, NULL, 0, NULL);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(
        AEE_SUCCESS, ret, "dspqueue_write_noblock with zero-length message should succeed");

    close_test_queue(queue);
}
TEST_CASE_METADATA(DspQueueWrite, WriteZeroLengthMessageSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_write")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Write with MESSAGE flag explicitly set
 * Expected: Returns AEE_SUCCESS
 * Type: positive
 */
TEST(DspQueueWrite, WriteWithMessageFlagSucceeds)
{
    dspqueue_t queue = create_test_queue();
    uint32_t msg = 0x11223344;

    int ret
        = dspqueue_write_noblock(queue, DSPQUEUE_PACKET_FLAG_MESSAGE, 0, NULL, 4, (uint8_t *)&msg);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_write_noblock with MESSAGE flag should succeed");

    close_test_queue(queue);
}
TEST_CASE_METADATA(DspQueueWrite, WriteWithMessageFlagSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_write")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Write multiple messages sequentially
 * Expected: All writes succeed
 * Type: positive
 */
TEST(DspQueueWrite, WriteMultipleMessagesSucceeds)
{
    dspqueue_t queue = create_test_queue();
    int i;

    for (i = 0; i < 10; i++) {
        uint32_t msg = i;
        int ret = dspqueue_write_noblock(queue, 0, 0, NULL, 4, (uint8_t *)&msg);
        REPORT_ERROR_CODE(ret);
        TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret, "Each write should succeed");
    }

    close_test_queue(queue);
}
TEST_CASE_METADATA(DspQueueWrite, WriteMultipleMessagesSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_write")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/* ========================================================================= */
/* Section 2: Negative Tests - Invalid Parameters                           */
/* ========================================================================= */

/**
 * Test: Write with NULL message buffer but non-zero length
 * Expected: Returns AEE_EBADPARM
 * Type: negative
 */
TEST(DspQueueWrite, WriteWithNullMessageBufferFails)
{
    dspqueue_t queue = create_test_queue();
    int ret = AEE_SUCCESS;

    TEST_UTILS_EXPECT_SEGFAULT_BEGIN()
    {
        ret = dspqueue_write_noblock(queue, 0, 0, NULL, 4, NULL);
        REPORT_ERROR_CODE(ret);

        TEST_ASSERT_NOT_EQUAL_MESSAGE(
            AEE_SUCCESS, ret, "Write with NULL message buffer and non-zero length must fail");
        TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_EBADPARM, ret, "Should return AEE_EBADPARM");
    }
    TEST_UTILS_EXPECT_SEGFAULT_END(
        "dspqueue_write_noblock with NULL message buffer caused segfault");

    /* Cleanup unconditionally — queue is still live if the call didn't segfault */
    close_test_queue(queue);
}
TEST_CASE_METADATA(DspQueueWrite, WriteWithNullMessageBufferFails,
                   TEST_METADATA_TAGS("DspQueue", "unit", "negative", "dspqueue_write")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Write with invalid queue handle (fabricated pointer)
 * Expected: Returns error or segfaults
 * Type: negative
 */
TEST(DspQueueWrite, WriteWithInvalidQueueHandleFails)
{
    dspqueue_t invalid_queue = (dspqueue_t)0xDEADBEEF;
    uint32_t msg = 0x12345678;
    int ret;

    TEST_UTILS_EXPECT_SEGFAULT_BEGIN()
    {
        ret = dspqueue_write_noblock(invalid_queue, 0, 0, NULL, 4, (uint8_t *)&msg);
        REPORT_ERROR_CODE(ret);

        TEST_ASSERT_NOT_EQUAL_MESSAGE(AEE_SUCCESS, ret,
                                      "Write with invalid queue handle must fail");
    }
    TEST_UTILS_EXPECT_SEGFAULT_END(
        "dspqueue_write_noblock with invalid queue handle caused segfault");
}
TEST_CASE_METADATA(DspQueueWrite, WriteWithInvalidQueueHandleFails,
                   TEST_METADATA_TAGS("DspQueue", "unit", "negative", "dspqueue_write")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Write with NULL buffer references but non-zero count
 * Expected: Returns AEE_EBADPARM
 * Type: negative
 */
TEST(DspQueueWrite, WriteWithNullBufferReferencesButNonZeroCountFails)
{
    dspqueue_t queue = create_test_queue();
    uint32_t msg = 0x12345678;
    int ret = AEE_SUCCESS;

    TEST_UTILS_EXPECT_SEGFAULT_BEGIN()
    {
        ret = dspqueue_write_noblock(queue, 0, 2, NULL, 4, (uint8_t *)&msg);
        REPORT_ERROR_CODE(ret);

        TEST_ASSERT_NOT_EQUAL_MESSAGE(AEE_SUCCESS, ret,
                                      "Write with NULL buffer array but non-zero count must fail");
        TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_EBADPARM, ret, "Should return AEE_EBADPARM");
    }
    TEST_UTILS_EXPECT_SEGFAULT_END("dspqueue_write_noblock with NULL buffer array caused segfault");

    /* Cleanup unconditionally — queue is still live if the call didn't segfault */
    close_test_queue(queue);
}
TEST_CASE_METADATA(DspQueueWrite, WriteWithNullBufferReferencesButNonZeroCountFails,
                   TEST_METADATA_TAGS("DspQueue", "unit", "negative", "dspqueue_write")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Write with excessive message size
 * Expected: Returns AEE_EBADPARM or AEE_EBUFFERTOOSMALL
 * Type: negative
 */
TEST(DspQueueWrite, WriteWithExcessiveMessageSizeFails)
{
    dspqueue_t queue = create_test_queue();
    uint32_t msg = 0x12345678;

    /* Try to write message larger than queue size */
    int ret = dspqueue_write_noblock(queue, 0, 0, NULL, QUEUE_SIZE_SMALL + 1000, (uint8_t *)&msg);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_NOT_EQUAL_MESSAGE(AEE_SUCCESS, ret, "Write with excessive message size must fail");
    TEST_ASSERT_TRUE_MESSAGE(((ret & 0xFFFF) == (AEE_EBADPARM & 0xFFFF))
                                 || ((ret & 0xFFFF) == (AEE_EBUFFERTOOSMALL & 0xFFFF)),
                             "Should return AEE_EBADPARM or AEE_EBUFFERTOOSMALL");

    close_test_queue(queue);
}
TEST_CASE_METADATA(DspQueueWrite, WriteWithExcessiveMessageSizeFails,
                   TEST_METADATA_TAGS("DspQueue", "unit", "negative", "dspqueue_write")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Write with invalid flags
 * Expected: Returns AEE_EBADPARM
 * Type: negative
 */
TEST(DspQueueWrite, WriteWithInvalidFlagsFails)
{
    dspqueue_t queue = create_test_queue();
    uint32_t msg = 0x12345678;

    /* Use undefined/invalid flag bits */
    int ret = dspqueue_write_noblock(queue, 0xFFFF0000, 0, NULL, 4, (uint8_t *)&msg);
    REPORT_ERROR_CODE(ret);

    /*
     * Cleanup BEFORE assertion: close the queue unconditionally so that a
     * longjmp from the assertion below cannot skip cleanup.
     */
    close_test_queue(queue);

    TEST_ASSERT_NOT_EQUAL_MESSAGE(AEE_SUCCESS, ret, "Write with invalid flags must fail");
    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_EBADPARM, ret, "Should return AEE_EBADPARM");
}
TEST_CASE_METADATA(DspQueueWrite, WriteWithInvalidFlagsFails,
                   TEST_METADATA_TAGS("DspQueue", "unit", "negative", "dspqueue_write")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/* ========================================================================= */
/* Section 3: Edge Cases and Boundary Conditions                            */
/* ========================================================================= */

/**
 * Test: Write with maximum valid message size
 * Expected: Returns AEE_SUCCESS
 * Type: edge case
 */
TEST(DspQueueWrite, WriteMaximumMessageSizeSucceeds)
{
    dspqueue_t queue = create_test_queue();
    void *large_msg = NULL;
    size_t max_msg_size = QUEUE_SIZE_SMALL - 100; /* Leave room for header */

    large_msg = malloc(max_msg_size);
    TEST_ASSERT_NOT_NULL(large_msg);
    memset(large_msg, 0xAB, max_msg_size);

    int ret = dspqueue_write_noblock(queue, 0, 0, NULL, max_msg_size, (uint8_t *)large_msg);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "Write with maximum message size should succeed");

    free(large_msg);
    close_test_queue(queue);
}
TEST_CASE_METADATA(DspQueueWrite, WriteMaximumMessageSizeSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_write")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Write with timeout of zero (should return immediately)
 * Expected: Returns AEE_SUCCESS or AEE_EWOULDBLOCK
 * Type: edge case
 */
TEST(DspQueueWrite, WriteWithZeroTimeoutReturnsImmediately)
{
    dspqueue_t queue = create_test_queue();
    uint32_t msg = 0x12345678;
    uint64_t t1, t2;
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    t1 = ts.tv_sec * 1000000ULL + ts.tv_nsec / 1000;

    int ret = dspqueue_write(queue, 0, 0, NULL, 4, (uint8_t *)&msg, 0);
    REPORT_ERROR_CODE(ret);

    clock_gettime(CLOCK_MONOTONIC, &ts);
    t2 = ts.tv_sec * 1000000ULL + ts.tv_nsec / 1000;

    /* Should return immediately (within 10ms) */
    TEST_ASSERT_LESS_THAN_MESSAGE(10000, (t2 - t1),
                                  "Write with zero timeout should return immediately");

    /* Result can be SUCCESS or EWOULDBLOCK depending on queue state */
    TEST_ASSERT_TRUE_MESSAGE((ret == AEE_SUCCESS) || (ret == AEE_EWOULDBLOCK),
                             "Should return SUCCESS or EWOULDBLOCK");

    close_test_queue(queue);
}
TEST_CASE_METADATA(DspQueueWrite, WriteWithZeroTimeoutReturnsImmediately,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_write")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Write with both MESSAGE and BUFFERS flags
 * Expected: Returns AEE_SUCCESS (both are valid)
 * Type: edge case
 */
TEST(DspQueueWrite, WriteWithBothMessageAndBuffersFlagsSucceeds)
{
    dspqueue_t queue = create_test_queue();
    uint32_t msg = 0x12345678;

    int ret
        = dspqueue_write_noblock(queue, DSPQUEUE_PACKET_FLAG_MESSAGE | DSPQUEUE_PACKET_FLAG_BUFFERS,
                                 0, NULL, 4, (uint8_t *)&msg);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "Write with both MESSAGE and BUFFERS flags should succeed");

    close_test_queue(queue);
}
TEST_CASE_METADATA(DspQueueWrite, WriteWithBothMessageAndBuffersFlagsSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_write")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Write with 1-byte message
 * Expected: Returns AEE_SUCCESS
 * Type: edge case
 */
TEST(DspQueueWrite, WriteOneByteMessageSucceeds)
{
    dspqueue_t queue = create_test_queue();
    uint8_t msg = 0x42;

    int ret = dspqueue_write_noblock(queue, 0, 0, NULL, 1, &msg);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret, "Write with 1-byte message should succeed");

    close_test_queue(queue);
}
TEST_CASE_METADATA(DspQueueWrite, WriteOneByteMessageSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_write")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/* ========================================================================= */
/* Section 4: Buffer Reference Validation                                   */
/* ========================================================================= */

/**
 * Test: Write with buffer references but zero count
 * Expected: Returns AEE_SUCCESS (buffer array ignored)
 * Type: edge case
 */
TEST(DspQueueWrite, WriteWithBufferArrayButZeroCountSucceeds)
{
    dspqueue_t queue = create_test_queue();
    uint32_t msg = 0x12345678;
    struct dspqueue_buffer dummy_buf;

    memset(&dummy_buf, 0, sizeof(dummy_buf));

    int ret = dspqueue_write_noblock(queue, 0, 0, &dummy_buf, 4, (uint8_t *)&msg);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "Write with buffer array but zero count should succeed");

    close_test_queue(queue);
}
TEST_CASE_METADATA(DspQueueWrite, WriteWithBufferArrayButZeroCountSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_write")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Write with excessive buffer count
 * Expected: Returns AEE_EBADPARM
 * Type: negative
 */
TEST(DspQueueWrite, WriteWithExcessiveBufferCountFails)
{
    dspqueue_t queue = create_test_queue();
    uint32_t msg = 0x12345678;
    struct dspqueue_buffer bufs[1];

    memset(bufs, 0, sizeof(bufs));

    /* Try with unreasonably large buffer count */
    int ret = dspqueue_write_noblock(queue, 0, 1000, bufs, 4, (uint8_t *)&msg);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_NOT_EQUAL_MESSAGE(AEE_SUCCESS, ret, "Write with excessive buffer count must fail");
    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_EBADPARM, ret, "Should return AEE_EBADPARM");

    close_test_queue(queue);
}
TEST_CASE_METADATA(DspQueueWrite, WriteWithExcessiveBufferCountFails,
                   TEST_METADATA_TAGS("DspQueue", "unit", "negative", "dspqueue_write")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/* ========================================================================= */
/* Group runner                                                              */
/* ========================================================================= */

TEST_GROUP_RUNNER(DspQueueWrite)
{
    /* Section 1: Positive Tests */
    RUN_TEST_CASE(DspQueueWrite, WriteNoBlockSmallMessageSucceeds);
    RUN_TEST_CASE(DspQueueWrite, WriteBlockingWithTimeoutSucceeds);
    RUN_TEST_CASE(DspQueueWrite, WriteWithInfiniteTimeoutSucceeds);
    RUN_TEST_CASE(DspQueueWrite, WriteZeroLengthMessageSucceeds);
    RUN_TEST_CASE(DspQueueWrite, WriteWithMessageFlagSucceeds);
    RUN_TEST_CASE(DspQueueWrite, WriteMultipleMessagesSucceeds);

    /* Section 2: Negative Tests */
    RUN_TEST_CASE(DspQueueWrite, WriteWithNullMessageBufferFails);
    RUN_TEST_CASE(DspQueueWrite, WriteWithInvalidQueueHandleFails);
    RUN_TEST_CASE(DspQueueWrite, WriteWithNullBufferReferencesButNonZeroCountFails);
    RUN_TEST_CASE(DspQueueWrite, WriteWithExcessiveMessageSizeFails);
    RUN_TEST_CASE(DspQueueWrite, WriteWithInvalidFlagsFails);

    /* Section 3: Edge Cases */
    RUN_TEST_CASE(DspQueueWrite, WriteMaximumMessageSizeSucceeds);
    RUN_TEST_CASE(DspQueueWrite, WriteWithZeroTimeoutReturnsImmediately);
    RUN_TEST_CASE(DspQueueWrite, WriteWithBothMessageAndBuffersFlagsSucceeds);
    RUN_TEST_CASE(DspQueueWrite, WriteOneByteMessageSucceeds);

    /* Section 4: Buffer Reference Validation */
    RUN_TEST_CASE(DspQueueWrite, WriteWithBufferArrayButZeroCountSucceeds);
    RUN_TEST_CASE(DspQueueWrite, WriteWithExcessiveBufferCountFails);
}
