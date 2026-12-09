// Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
// SPDX-License-Identifier: BSD-3-Clause

#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "fastrpc_config_parser.h"
#include "sns_paths.h"

#ifndef FASTRPC_STATE_DIR
#define FASTRPC_STATE_DIR "/var/lib/fastrpc"
#endif

/*
 * Sensors firmware uses fixed Android paths for its configuration and
 * registry. Serve the configuration from the board directory and keep the
 * registry in a writable per-board state directory.
 */
static const char *const sensors_cfg_dirs[] = {
    "/etc/sensors",
    "/system/etc/sensors",
    "/vendor/etc/sensors",
    "/system/vendor/etc/sensors",
};

static const char *const sensors_reg_dirs[] = {
    "/mnt/vendor/persist/sensors/registry",
    "/persist/sensors/registry",
};

static int normalize_path(const char *in, char *out, size_t len) {
  size_t o = 0;

  if (in[0] != '/' || len < 2)
    return -1;
  out[o++] = '/';
  while (*in) {
    const char *seg;
    size_t n;

    while (*in == '/')
      in++;
    seg = in;
    n = strcspn(seg, "/");
    in += n;
    if (n == 0 || (n == 1 && seg[0] == '.'))
      continue;
    if (n == 2 && seg[0] == '.' && seg[1] == '.') {
      while (o > 1 && out[o - 1] != '/')
        o--;
      if (o > 1)
        o--;
      continue;
    }
    if (o > 1)
      out[o++] = '/';
    if (o + n + 1 > len)
      return -1;
    memcpy(out + o, seg, n);
    o += n;
  }
  out[o] = '\0';
  return 0;
}

static const char *path_under(const char *path, const char *dir) {
  size_t n = strlen(dir);

  if (strncmp(path, dir, n) || (path[n] != '\0' && path[n] != '/'))
    return NULL;
  return path + n;
}

/* soc/vendor/board: the last three components of the board directory */
static const char *board_id(const char *board) {
  const char *p = board + strlen(board);
  int i;

  for (i = 0; i < 3 && p > board; i++)
    while (--p > board && *p != '/')
      ;
  return *p == '/' ? p + 1 : p;
}

static void mkdir_parents(char *path) {
  char *p;

  for (p = path + 1; (p = strchr(p, '/')); p++) {
    *p = '\0';
    mkdir(path, 0755);
    *p = '/';
  }
}

const char *sns_map_path(const char *name, char *buf, size_t len, bool write) {
  const char *board = fastrpc_get_board_dir();
  char norm[PATH_MAX];
  const char *rest;
  size_t i;
  int n;

  if (!name || !board || normalize_path(name, norm, sizeof(norm)))
    return name;

  for (i = 0; i < sizeof(sensors_cfg_dirs) / sizeof(sensors_cfg_dirs[0]); i++) {
    rest = path_under(norm, sensors_cfg_dirs[i]);
    if (!rest)
      continue;
    n = snprintf(buf, len, "%s/sensors%s", board, rest);
    goto mapped;
  }

  for (i = 0; i < sizeof(sensors_reg_dirs) / sizeof(sensors_reg_dirs[0]); i++) {
    size_t root;

    rest = path_under(norm, sensors_reg_dirs[i]);
    if (!rest)
      continue;
    n = snprintf(buf, len, "%s/sensors/%s", FASTRPC_STATE_DIR, board_id(board));
    if (n < 0 || (size_t)n >= len)
      return name;
    root = n;
    n = snprintf(buf + root, len - root, "%s", rest);
    if (n < 0 || (size_t)n >= len - root)
      return name;
    if (write) {
      mkdir_parents(buf);
    } else if (access(buf, F_OK)) {
      /* Not generated yet: fall back to the defaults shipped for the board */
      n = snprintf(buf, len, "%s/sensors%s", board, rest);
      goto mapped;
    }
    n = root + n;
    goto mapped;
  }
  return name;

mapped:
  if (n < 0 || (size_t)n >= len)
    return name;
  return buf;
}
