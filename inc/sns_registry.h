// Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
// SPDX-License-Identifier: BSD-3-Clause

#ifndef SNS_REGISTRY_H
#define SNS_REGISTRY_H

#include <stdint.h>

#include "remote.h"

int sns_registry_skel_invoke(uint32_t sc, remote_arg *pra);

#endif /* SNS_REGISTRY_H */
