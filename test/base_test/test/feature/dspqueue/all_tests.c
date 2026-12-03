// Copyright (c) Qualcomm Innovation Center, Inc. All rights reserved.
// SPDX-License-Identifier: BSD-3-Clause

/**
 * @file feature/dspqueue/all_tests.c
 * @brief Suite runner for the "dspqueue" feature test suite.
 *
 * Discovered by base_test_add_category() in test/feature/CMakeLists.txt,
 * which links every source in this directory into the suite library and
 * calls run_dspqueue_feature_tests() from the generated feature dispatcher.
 * Per-test FastRPC setup lives in each group's TEST_SETUP.
 *
 * To add a new test group to this suite:
 *   1. Create feature/dspqueue/test_<name>.c with TEST_GROUP / TEST /
 *      TEST_SETUP / TEST_TEAR_DOWN / TEST_GROUP_RUNNER.
 *   2. Add a forward declaration for TEST_<Name>_GROUP_RUNNER below.
 *   3. Add a RUN_TEST_GROUP(<Name>) call in run_dspqueue_feature_tests().
 *   4. Add TEST_CASE_METADATA for every new test case.
 */

#include "test_utils.h"
#include "unity_fixture.h"

/* ---- Group runner forward declarations ---------------------------------- */
void TEST_DspQueueEchoFlow_GROUP_RUNNER(void);
void TEST_DspQueueDataProcessingFlow_GROUP_RUNNER(void);
void TEST_DspQueueBufferManagement_GROUP_RUNNER(void);

/* ---- Suite entry point -------------------------------------------------- */

/**
 * @brief Run all test groups in the "dspqueue" feature suite.
 *
 * Called by the generated run_feature_suite_tests() dispatcher.
 */
void run_dspqueue_feature_tests(void)
{
    RUN_TEST_GROUP(DspQueueEchoFlow);
    RUN_TEST_GROUP(DspQueueDataProcessingFlow);
    RUN_TEST_GROUP(DspQueueBufferManagement);
}
