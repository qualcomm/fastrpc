// Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
// SPDX-License-Identifier: BSD-3-Clause

#ifndef SNS_PATHS_H
#define SNS_PATHS_H

#include <stdbool.h>
#include <stddef.h>

const char *sns_map_path(const char *name, char *buf, size_t len, bool write);

#endif /* SNS_PATHS_H */
