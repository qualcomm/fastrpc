// Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
// SPDX-License-Identifier: BSD-3-Clause

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "AEEStdErr.h"
#include "fastrpc_config_parser.h"
#include "remote.h"
#include "sns_registry.h"

/*
 * Sensors firmware asks the apps side for Android system properties and
 * socinfo values (hw_platform, soc_id, persist.vendor.sensors.*) through the
 * sns_registry interface. Answer them from <board>/socinfo/<name>: a missing
 * file reads as "false", an empty one as "true", anything else as its contents.
 */

#define SNS_REGISTRY_GET_SC REMOTE_SCALARS_MAKE(0, 2, 1)

static int read_value(const char *board, const char *name, char *out,
                      size_t len) {
  char path[PATH_MAX];
  FILE *f;
  size_t n;

  if (snprintf(path, sizeof(path), "%s/socinfo/%s", board, name) >=
      (int)sizeof(path))
    return -1;
  f = fopen(path, "r");
  if (!f)
    return -1;
  n = fread(out, 1, len - 1, f);
  fclose(f);
  while (n && (out[n - 1] == '\n' || out[n - 1] == ' '))
    n--;
  out[n] = '\0';
  return 0;
}

int sns_registry_skel_invoke(uint32_t sc, remote_arg *pra) {
  const char *board = fastrpc_get_board_dir();
  char name[NAME_MAX + 1];
  char *out;
  size_t outlen;

  if (sc != SNS_REGISTRY_GET_SC || !board)
    return AEE_EUNSUPPORTED;

  if (snprintf(name, sizeof(name), "%.*s", (int)pra[1].buf.nLen,
               (const char *)pra[1].buf.pv) >= (int)sizeof(name))
    return AEE_EBADPARM;
  if (!name[0] || name[0] == '.' || strchr(name, '/'))
    return AEE_EBADPARM;

  out = pra[2].buf.pv;
  outlen = pra[2].buf.nLen;
  if (!outlen)
    return AEE_EBADPARM;

  if (read_value(board, name, out, outlen))
    snprintf(out, outlen, "false");
  else if (!out[0])
    snprintf(out, outlen, "true");

  return AEE_SUCCESS;
}
