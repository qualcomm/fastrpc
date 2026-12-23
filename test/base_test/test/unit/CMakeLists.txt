# Copyright (c) Qualcomm Innovation Center, Inc. All rights reserved.
# SPDX-License-Identifier: BSD-3-Clause
#
# Unit suites exercise individual FastRPC CPU-side APIs.  Each direct child
# directory with an all_tests.c manifest is a suite whose entry point is
# run_<suite>_unit_tests().

include("${CMAKE_SOURCE_DIR}/cmake/regular_test_category.cmake")

base_test_add_category(
    CATEGORY             unit
    CATEGORY_ROOT        "${CMAKE_CURRENT_SOURCE_DIR}"
    SUITE_TARGET_PREFIX  unit
    SUITE_ENTRY_SUFFIX   unit_tests
    DISPATCH_FUNCTION    run_unit_suite_tests
    DISPATCH_SOURCE_VAR  UNIT_CATEGORY_DISPATCH_SOURCE
    SUITE_LIBS_VAR       UNIT_SUITE_LIBS
)

set(ALL_SUITE_LIBS ${ALL_SUITE_LIBS} ${UNIT_SUITE_LIBS} PARENT_SCOPE)
set(REGULAR_CATEGORY_DISPATCH_SOURCES
    ${REGULAR_CATEGORY_DISPATCH_SOURCES}
    "${UNIT_CATEGORY_DISPATCH_SOURCE}"
    PARENT_SCOPE)
