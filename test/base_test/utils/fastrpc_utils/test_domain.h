// Copyright (c) Qualcomm Innovation Center, Inc. All rights reserved.
// SPDX-License-Identifier: BSD-3-Clause

#ifndef TEST_DOMAIN_H
#define TEST_DOMAIN_H

#include <stddef.h>

#ifndef NUM_DOMAINS
#define NUM_DOMAINS 8
#endif

/* Keep the base-test domain IDs local to the domain utility. These values
 * match the FastRPC domain IDs without depending on remote.h for them. */
typedef enum {
    TEST_DOMAIN_ADSP_ID = 0,
    TEST_DOMAIN_MDSP_ID = 1,
    TEST_DOMAIN_SDSP_ID = 2,
    TEST_DOMAIN_CDSP_ID = 3,
    TEST_DOMAIN_CDSP1_ID = 4,
    TEST_DOMAIN_GDSP0_ID = 5,
    TEST_DOMAIN_GDSP1_ID = 6,
} test_domain_id_t;

/* DSP core families. Several domains can share one core type (CDSP and CDSP1
 * are both CDSP cores); use these to gate tests on a capability of the core
 * rather than on individual domain IDs. */
typedef enum {
    TEST_CORE_ADSP = 0,
    TEST_CORE_MDSP = 1,
    TEST_CORE_SDSP = 2,
    TEST_CORE_CDSP = 3,
    TEST_CORE_GDSP = 4,
} test_dsp_core_t;

#ifndef TEST_DOMAIN_DEFAULT_ID
#define TEST_DOMAIN_DEFAULT_ID TEST_DOMAIN_CDSP_ID
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Returns non-zero when domain_id is a supported FastRPC domain. */
int test_domain_is_supported(int domain_id);

/* Returns the number of supported domains used for explicit-domain capacity. */
int test_domain_count(void);

/* Returns the DSP core type of domain_id, or -1 when the domain is unknown. */
int test_domain_core_for(int domain_id);

/* Returns a printable name for a test_dsp_core_t value, or NULL if invalid. */
const char *test_domain_core_name(int core);

/* Discovers running domains with usable FastRPC device nodes. */
int test_domain_discover(int domains[NUM_DOMAINS]);

/* Domain URI and name helpers retained under their existing public names. */
int test_utils_domain_uri(char *buf, size_t buflen);
int test_utils_domain_uri_for(int domain_id, char *buf, size_t buflen);
const char *test_utils_domain_name(void);
const char *test_utils_domain_name_for(int domain_id);

#ifdef __cplusplus
}
#endif

#endif /* TEST_DOMAIN_H */
