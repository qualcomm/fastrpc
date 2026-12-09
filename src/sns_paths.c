// Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
// SPDX-License-Identifier: BSD-3-Clause

#include <dirent.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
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

static int state_dir(const char *board, char *buf, size_t len) {
  int n = snprintf(buf, len, "%s/sensors/%s", FASTRPC_STATE_DIR, board_id(board));

  return n < 0 || (size_t)n >= len ? -1 : n;
}

static int json_filter(const struct dirent *d) {
  size_t n = strlen(d->d_name);

  /* sensinghub leaves CHRE out of the generated lists too */
  return n > 5 && !strcmp(d->d_name + n - 5, ".json") &&
         strcmp(d->d_name, "chre_dynamic_sensors.json");
}

static const char *json_list(const char *board, char *buf, size_t len) {
  static bool generated;
  char cfg[PATH_MAX], tmp[PATH_MAX];
  struct dirent **ents;
  const char *ret = NULL;
  FILE *f;
  int i, n;

  if (state_dir(board, buf, len) < 0 ||
      strlen(buf) + sizeof("/config/json.lst") > len)
    return NULL;
  strcat(buf, "/config/json.lst");
  if (generated && !access(buf, F_OK))
    return buf;

  snprintf(cfg, sizeof(cfg), "%s/sensors/config", board);
  n = scandir(cfg, &ents, json_filter, alphasort);
  if (n < 0)
    return NULL;

  if ((size_t)snprintf(tmp, sizeof(tmp), "%s.tmp", buf) < sizeof(tmp)) {
    mkdir_parents(tmp);
    f = fopen(tmp, "w");
    if (f) {
      for (i = 0; i < n; i++)
        fprintf(f, "%s\n", ents[i]->d_name);
      if (!fclose(f) && !rename(tmp, buf)) {
        generated = true;
        ret = buf;
      } else {
        unlink(tmp);
      }
    }
  }

  for (i = 0; i < n; i++)
    free(ents[i]);
  free(ents);
  return ret;
}

const char *sns_map_path(const char *name, char *buf, size_t len, bool write) {
  const char *board = fastrpc_get_board_dir();
  char norm[PATH_MAX];
  const char *rest;
  size_t i;
  int n;

  if (!name || !board || normalize_path(name, norm, sizeof(norm)))
    return name;

  /* Some firmware looks the list up by bare name along DSP_LIBRARY_PATH */
  rest = path_under(norm, board);
  if (!write && rest && (rest = strrchr(rest, '/')) && !strcmp(rest, "/json.lst")) {
    const char *list = json_list(board, buf, len);

    return list ? list : name;
  }

  for (i = 0; i < sizeof(sensors_cfg_dirs) / sizeof(sensors_cfg_dirs[0]); i++) {
    rest = path_under(norm, sensors_cfg_dirs[i]);
    if (!rest)
      continue;
    if (!write && !strcmp(rest, "/config/json.lst")) {
      const char *list = json_list(board, buf, len);

      return list ? list : name;
    }
    n = snprintf(buf, len, "%s/sensors%s", board, rest);
    goto mapped;
  }

  for (i = 0; i < sizeof(sensors_reg_dirs) / sizeof(sensors_reg_dirs[0]); i++) {
    size_t root;

    rest = path_under(norm, sensors_reg_dirs[i]);
    if (!rest)
      continue;
    n = state_dir(board, buf, len);
    if (n < 0)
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
