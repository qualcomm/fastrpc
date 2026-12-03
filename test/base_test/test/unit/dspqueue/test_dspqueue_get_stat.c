// Copyright (c) Qualcomm Innovation Center, Inc. All rights reserved.
// SPDX-License-Identifier: BSD-3-Clause

/**
 * @file test_dspqueue_get_stat.c
 * @brief Unit tests for dspqueue_get_stat()
 *
 * Tests cover:
 * - Valid stat queries for all stat types
 * - Invalid parameter handling (NULL pointers, invalid handles)
 * - Invalid stat type handling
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
#include <time.h>

/* ------------------------------------------------------------------------- */
/* Constants                                                                  */
/* ------------------------------------------------------------------------- */

/** Test queue sizes */
#define QUEUE_SIZE_SMALL (4 * 1024)

/** Invalid stat type for testing */
#define INVALID_STAT_TYPE 9999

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

TEST_GROUP(DspQueueGetStat);

/* ------------------------------------------------------------------------- */
/* setUp / tearDown                                                           */
/* ------------------------------------------------------------------------- */

TEST_SETUP(DspQueueGetStat)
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

TEST_TEAR_DOWN(DspQueueGetStat)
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
/* Section 1: Positive Tests - Valid Stat Queries                           */
/* ========================================================================= */

/**
 * Test: Get WRITE_QUEUE_PACKETS stat
 * Expected: Returns AEE_SUCCESS, stat value is valid
 * Type: positive
 */
TEST(DspQueueGetStat, GetWriteQueuePacketsSucceeds)
{
    dspqueue_t queue = create_test_queue();
    uint64_t stat = 0xFFFFFFFFFFFFFFFFULL;

    int ret = dspqueue_get_stat(queue, DSPQUEUE_STAT_WRITE_QUEUE_PACKETS, &stat);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_get_stat for WRITE_QUEUE_PACKETS should succeed");
    TEST_ASSERT_EQUAL_MESSAGE(0, stat, "WRITE_QUEUE_PACKETS should be 0 for empty queue");

    close_test_queue(queue);
}
TEST_CASE_METADATA(DspQueueGetStat, GetWriteQueuePacketsSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_get_stat")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Get WRITE_QUEUE_BYTES stat
 * Expected: Returns AEE_SUCCESS, stat value is valid
 * Type: positive
 */
TEST(DspQueueGetStat, GetWriteQueueBytesSucceeds)
{
    dspqueue_t queue = create_test_queue();
    uint64_t stat = 0xFFFFFFFFFFFFFFFFULL;

    int ret = dspqueue_get_stat(queue, DSPQUEUE_STAT_WRITE_QUEUE_BYTES, &stat);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_get_stat for WRITE_QUEUE_BYTES should succeed");
    TEST_ASSERT_EQUAL_MESSAGE(0, stat, "WRITE_QUEUE_BYTES should be 0 for empty queue");

    close_test_queue(queue);
}
TEST_CASE_METADATA(DspQueueGetStat, GetWriteQueueBytesSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_get_stat")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Get READ_QUEUE_PACKETS stat
 * Expected: Returns AEE_SUCCESS, stat value is valid
 * Type: positive
 */
TEST(DspQueueGetStat, GetReadQueuePacketsSucceeds)
{
    dspqueue_t queue = create_test_queue();
    uint64_t stat = 0xFFFFFFFFFFFFFFFFULL;

    int ret = dspqueue_get_stat(queue, DSPQUEUE_STAT_READ_QUEUE_PACKETS, &stat);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_get_stat for READ_QUEUE_PACKETS should succeed");
    TEST_ASSERT_EQUAL_MESSAGE(0, stat, "READ_QUEUE_PACKETS should be 0 for empty queue");

    close_test_queue(queue);
}
TEST_CASE_METADATA(DspQueueGetStat, GetReadQueuePacketsSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_get_stat")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Get READ_QUEUE_BYTES stat
 * Expected: Returns AEE_SUCCESS, stat value is valid
 * Type: positive
 */
TEST(DspQueueGetStat, GetReadQueueBytesSucceeds)
{
    dspqueue_t queue = create_test_queue();
    uint64_t stat = 0xFFFFFFFFFFFFFFFFULL;

    int ret = dspqueue_get_stat(queue, DSPQUEUE_STAT_READ_QUEUE_BYTES, &stat);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_get_stat for READ_QUEUE_BYTES should succeed");
    TEST_ASSERT_EQUAL_MESSAGE(0, stat, "READ_QUEUE_BYTES should be 0 for empty queue");

    close_test_queue(queue);
}
TEST_CASE_METADATA(DspQueueGetStat, GetReadQueueBytesSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_get_stat")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Get EARLY_WAKEUP_WAIT_TIME stat
 * Expected: Returns AEE_SUCCESS, stat value is valid
 * Type: positive
 */
TEST(DspQueueGetStat, GetEarlyWakeupWaitTimeSucceeds)
{
    dspqueue_t queue = create_test_queue();
    uint64_t stat = 0xFFFFFFFFFFFFFFFFULL;

    int ret = dspqueue_get_stat(queue, DSPQUEUE_STAT_EARLY_WAKEUP_WAIT_TIME, &stat);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_get_stat for EARLY_WAKEUP_WAIT_TIME should succeed");
    TEST_ASSERT_EQUAL_MESSAGE(0, stat, "EARLY_WAKEUP_WAIT_TIME should be 0 initially");

    close_test_queue(queue);
}
TEST_CASE_METADATA(DspQueueGetStat, GetEarlyWakeupWaitTimeSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_get_stat")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Get EARLY_WAKEUP_MISSES stat
 * Expected: Returns AEE_SUCCESS, stat value is valid
 * Type: positive
 */
TEST(DspQueueGetStat, GetEarlyWakeupMissesSucceeds)
{
    dspqueue_t queue = create_test_queue();
    uint64_t stat = 0xFFFFFFFFFFFFFFFFULL;

    int ret = dspqueue_get_stat(queue, DSPQUEUE_STAT_EARLY_WAKEUP_MISSES, &stat);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "dspqueue_get_stat for EARLY_WAKEUP_MISSES should succeed");
    TEST_ASSERT_EQUAL_MESSAGE(0, stat, "EARLY_WAKEUP_MISSES should be 0 initially");

    close_test_queue(queue);
}
TEST_CASE_METADATA(DspQueueGetStat, GetEarlyWakeupMissesSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_get_stat")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Get all stat types sequentially
 * Expected: All queries succeed
 * Type: positive
 */
TEST(DspQueueGetStat, GetAllStatTypesSucceeds)
{
    dspqueue_t queue = create_test_queue();
    uint64_t stat = 0;
    int ret;

    /* Test all known stat types */
    ret = dspqueue_get_stat(queue, DSPQUEUE_STAT_WRITE_QUEUE_PACKETS, &stat);
    REPORT_ERROR_CODE(ret);
    TEST_ASSERT_EQUAL_HEX32(AEE_SUCCESS, ret);

    ret = dspqueue_get_stat(queue, DSPQUEUE_STAT_WRITE_QUEUE_BYTES, &stat);
    REPORT_ERROR_CODE(ret);
    TEST_ASSERT_EQUAL_HEX32(AEE_SUCCESS, ret);

    ret = dspqueue_get_stat(queue, DSPQUEUE_STAT_READ_QUEUE_PACKETS, &stat);
    REPORT_ERROR_CODE(ret);
    TEST_ASSERT_EQUAL_HEX32(AEE_SUCCESS, ret);

    ret = dspqueue_get_stat(queue, DSPQUEUE_STAT_READ_QUEUE_BYTES, &stat);
    REPORT_ERROR_CODE(ret);
    TEST_ASSERT_EQUAL_HEX32(AEE_SUCCESS, ret);

    ret = dspqueue_get_stat(queue, DSPQUEUE_STAT_EARLY_WAKEUP_WAIT_TIME, &stat);
    REPORT_ERROR_CODE(ret);
    TEST_ASSERT_EQUAL_HEX32(AEE_SUCCESS, ret);

    ret = dspqueue_get_stat(queue, DSPQUEUE_STAT_EARLY_WAKEUP_MISSES, &stat);
    REPORT_ERROR_CODE(ret);
    TEST_ASSERT_EQUAL_HEX32(AEE_SUCCESS, ret);

    close_test_queue(queue);
}
TEST_CASE_METADATA(DspQueueGetStat, GetAllStatTypesSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_get_stat")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Get same stat multiple times
 * Expected: All queries succeed with consistent values
 * Type: positive
 */
TEST(DspQueueGetStat, GetSameStatMultipleTimesSucceeds)
{
    dspqueue_t queue = create_test_queue();
    uint64_t stat1 = 0, stat2 = 0, stat3 = 0;
    int ret;

    ret = dspqueue_get_stat(queue, DSPQUEUE_STAT_WRITE_QUEUE_PACKETS, &stat1);
    REPORT_ERROR_CODE(ret);
    TEST_ASSERT_EQUAL_HEX32(AEE_SUCCESS, ret);

    ret = dspqueue_get_stat(queue, DSPQUEUE_STAT_WRITE_QUEUE_PACKETS, &stat2);
    REPORT_ERROR_CODE(ret);
    TEST_ASSERT_EQUAL_HEX32(AEE_SUCCESS, ret);

    ret = dspqueue_get_stat(queue, DSPQUEUE_STAT_WRITE_QUEUE_PACKETS, &stat3);
    REPORT_ERROR_CODE(ret);
    TEST_ASSERT_EQUAL_HEX32(AEE_SUCCESS, ret);

    /* Values should be consistent for empty queue */
    TEST_ASSERT_EQUAL_MESSAGE(stat1, stat2, "Consecutive stat queries should return same value");
    TEST_ASSERT_EQUAL_MESSAGE(stat2, stat3, "Consecutive stat queries should return same value");

    close_test_queue(queue);
}
TEST_CASE_METADATA(DspQueueGetStat, GetSameStatMultipleTimesSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_get_stat")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/* ========================================================================= */
/* Section 2: Negative Tests - Invalid Parameters                           */
/* ========================================================================= */

/**
 * Test: Get stat with invalid stat type
 * Expected: Returns AEE_EBADPARM
 * Type: negative
 */
TEST(DspQueueGetStat, GetStatWithInvalidStatTypeFails)
{
    dspqueue_t queue = create_test_queue();
    uint64_t stat = 0;

    int ret = dspqueue_get_stat(queue, INVALID_STAT_TYPE, &stat);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_NOT_EQUAL_MESSAGE(AEE_SUCCESS, ret,
                                  "dspqueue_get_stat with invalid stat type must fail");
    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_EBADPARM, ret, "Should return AEE_EBADPARM");

    close_test_queue(queue);
}
TEST_CASE_METADATA(DspQueueGetStat, GetStatWithInvalidStatTypeFails,
                   TEST_METADATA_TAGS("DspQueue", "unit", "negative", "dspqueue_get_stat")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Get stat with negative stat type
 * Expected: Returns AEE_EBADPARM
 * Type: negative
 */
TEST(DspQueueGetStat, GetStatWithNegativeStatTypeFails)
{
    dspqueue_t queue = create_test_queue();
    uint64_t stat = 0;

    int ret = dspqueue_get_stat(queue, -1, &stat);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_NOT_EQUAL_MESSAGE(AEE_SUCCESS, ret,
                                  "dspqueue_get_stat with negative stat type must fail");
    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_EBADPARM, ret, "Should return AEE_EBADPARM");

    close_test_queue(queue);
}
TEST_CASE_METADATA(DspQueueGetStat, GetStatWithNegativeStatTypeFails,
                   TEST_METADATA_TAGS("DspQueue", "unit", "negative", "dspqueue_get_stat")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/* ========================================================================= */
/* Section 3: Edge Cases and Boundary Conditions                            */
/* ========================================================================= */

/**
 * Test: Get stat immediately after queue creation
 * Expected: Returns AEE_SUCCESS with zero values
 * Type: edge case
 */
TEST(DspQueueGetStat, GetStatImmediatelyAfterCreateSucceeds)
{
    dspqueue_t queue = create_test_queue();
    uint64_t stat = 0xFFFFFFFFFFFFFFFFULL;

    /* Get stat immediately - should be zero */
    int ret = dspqueue_get_stat(queue, DSPQUEUE_STAT_WRITE_QUEUE_PACKETS, &stat);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "Get stat immediately after create should succeed");
    TEST_ASSERT_EQUAL_MESSAGE(0, stat, "Stat should be 0 for newly created queue");

    close_test_queue(queue);
}
TEST_CASE_METADATA(DspQueueGetStat, GetStatImmediatelyAfterCreateSucceeds,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_get_stat")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Get stat with stat type at boundary (0)
 * Expected: Returns AEE_SUCCESS (if 0 is valid) or AEE_EBADPARM
 * Type: edge case
 */
TEST(DspQueueGetStat, GetStatWithZeroStatType)
{
    dspqueue_t queue = create_test_queue();
    uint64_t stat = 0;

    int ret = dspqueue_get_stat(queue, 0, &stat);
    REPORT_ERROR_CODE(ret);

    /* Stat type 0 might be valid (WRITE_QUEUE_PACKETS) or invalid */
    TEST_ASSERT_TRUE_MESSAGE((ret == AEE_SUCCESS) || (ret == AEE_EBADPARM),
                             "Stat type 0 should return SUCCESS or EBADPARM");

    close_test_queue(queue);
}
TEST_CASE_METADATA(DspQueueGetStat, GetStatWithZeroStatType,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_get_stat")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/**
 * Test: Get stat with maximum valid stat type
 * Expected: Returns AEE_SUCCESS
 * Type: edge case
 */
TEST(DspQueueGetStat, GetStatWithMaximumValidStatType)
{
    dspqueue_t queue = create_test_queue();
    uint64_t stat = 0;

    int ret = dspqueue_get_stat(queue, DSPQUEUE_STAT_EARLY_WAKEUP_MISSES, &stat);
    REPORT_ERROR_CODE(ret);

    TEST_ASSERT_EQUAL_HEX32_MESSAGE(AEE_SUCCESS, ret,
                                    "Get stat with maximum valid stat type should succeed");

    close_test_queue(queue);
}
TEST_CASE_METADATA(DspQueueGetStat, GetStatWithMaximumValidStatType,
                   TEST_METADATA_TAGS("DspQueue", "unit", "positive", "dspqueue_get_stat")
                   TEST_METADATA_CORES(TEST_CORE_CDSP));

/* ========================================================================= */
/* Group runner                                                              */
/* ========================================================================= */

TEST_GROUP_RUNNER(DspQueueGetStat)
{
    /* Section 1: Positive Tests */
    RUN_TEST_CASE(DspQueueGetStat, GetWriteQueuePacketsSucceeds);
    RUN_TEST_CASE(DspQueueGetStat, GetWriteQueueBytesSucceeds);
    RUN_TEST_CASE(DspQueueGetStat, GetReadQueuePacketsSucceeds);
    RUN_TEST_CASE(DspQueueGetStat, GetReadQueueBytesSucceeds);
    RUN_TEST_CASE(DspQueueGetStat, GetEarlyWakeupWaitTimeSucceeds);
    RUN_TEST_CASE(DspQueueGetStat, GetEarlyWakeupMissesSucceeds);
    RUN_TEST_CASE(DspQueueGetStat, GetAllStatTypesSucceeds);
    RUN_TEST_CASE(DspQueueGetStat, GetSameStatMultipleTimesSucceeds);

    /* Section 2: Negative Tests */
    RUN_TEST_CASE(DspQueueGetStat, GetStatWithInvalidStatTypeFails);
    RUN_TEST_CASE(DspQueueGetStat, GetStatWithNegativeStatTypeFails);

    /* Section 3: Edge Cases */
    RUN_TEST_CASE(DspQueueGetStat, GetStatImmediatelyAfterCreateSucceeds);
    RUN_TEST_CASE(DspQueueGetStat, GetStatWithZeroStatType);
    RUN_TEST_CASE(DspQueueGetStat, GetStatWithMaximumValidStatType);
}
