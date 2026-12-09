// Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
// SPDX-License-Identifier: BSD-3-Clause

#ifndef FASTRPC_YAML_PARSER_H
#define FASTRPC_YAML_PARSER_H

#include <limits.h>

#include "fastrpc_common.h"

// DEFAULT_DSP_SEARCH_PATHS intentionally left empty - these paths should be provided through configuration files
#ifndef DEFAULT_DSP_SEARCH_PATHS
#define DEFAULT_DSP_SEARCH_PATHS ""
#endif
#define DSP_LIB_KEY "DSP_LIBRARY_PATH"

/*
 * Per-domain YAML keys for the Hexagon architecture version string (e.g. "v65").
 * Only legacy domains (ADSP=0, MDSP=1, SDSP=2, CDSP=3) are supported;
 * newer domains use the ARCH_VER capability instead.
 */
extern const char *DSP_ARCH_KEY[NUM_DOMAINS];

extern char DSP_LIBS_LOCATION[PATH_MAX];

void configure_dsp_paths();

#ifndef __ANDROID__
const char *get_dsp_arch_from_yaml(int domain);
const char *fastrpc_get_board_dir(void);
#else
static inline const char *get_dsp_arch_from_yaml(int domain) { return NULL; }
static inline const char *fastrpc_get_board_dir(void) { return NULL; }
#endif

#endif /*FASTRPC_YAML_PARSER_H*/
