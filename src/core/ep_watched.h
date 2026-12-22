#ifndef OPENTV_EP_WATCHED_H
#define OPENTV_EP_WATCHED_H

#include "core/store.h"
#include "cJSON.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Compact persistent Watched Episode tracker using 64-bit FNV-1a hashes.
   Stored under existing store_get/store_set key "ep_watched" (zero schema break). */

#define EP_WATCHED_MAX 256

static uint64_t g_epWatched[EP_WATCHED_MAX];
static int      g_epWatchedCnt = 0;
static int      g_epWatchedLoaded = 0;

static inline uint64_t ep_watch_hash(const char *s) {
  if (!s || !*s) return 0ULL;
  uint64_t h = 14695981039346656037ULL;
  for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
    h ^= (uint64_t)(*p);
    h *= 1099511628211ULL;
  }
  return h ? h : 1ULL;
}

static inline void ep_watch_load(void) {
  if (g_epWatchedLoaded) return;
  g_epWatchedLoaded = 1;
  g_epWatchedCnt = 0;
  const char *raw = store_get("ep_watched", "");
  if (!raw || !*raw) return;
  cJSON *arr = cJSON_Parse(raw);
  if (!arr || !cJSON_IsArray(arr)) { if (arr) cJSON_Delete(arr); return; }
  cJSON *el;
  cJSON_ArrayForEach(el, arr) {
    if (g_epWatchedCnt >= EP_WATCHED_MAX) break;
    if (!cJSON_IsString(el) || !el->valuestring || !*el->valuestring) continue;
    uint64_t h = (uint64_t)strtoull(el->valuestring, NULL, 16);
    if (h) g_epWatched[g_epWatchedCnt++] = h;
  }
  cJSON_Delete(arr);
}

static inline void ep_watch_save(void) {
  cJSON *arr = cJSON_CreateArray();
  for (int i = 0; i < g_epWatchedCnt; i++) {
    char buf[20];
    snprintf(buf, sizeof buf, "%llx", (unsigned long long)g_epWatched[i]);
    cJSON_AddItemToArray(arr, cJSON_CreateString(buf));
  }
  char *s = cJSON_PrintUnformatted(arr);
  cJSON_Delete(arr);
  if (s) {
    store_set("ep_watched", s);
    free(s);
  }
}

static inline int ep_is_watched(const char *streamUrl) {
  ep_watch_load();
  uint64_t h = ep_watch_hash(streamUrl);
  if (!h) return 0;
  for (int i = 0; i < g_epWatchedCnt; i++) {
    if (g_epWatched[i] == h) return 1;
  }
  return 0;
}

static inline void ep_mark_watched(const char *streamUrl, int watched) {
  ep_watch_load();
  uint64_t h = ep_watch_hash(streamUrl);
  if (!h) return;
  int found = -1;
  for (int i = 0; i < g_epWatchedCnt; i++) {
    if (g_epWatched[i] == h) { found = i; break; }
  }
  if (watched) {
    if (found == 0) return;
    if (found > 0) {
      for (int i = found; i > 0; i--) g_epWatched[i] = g_epWatched[i - 1];
    } else {
      int move = g_epWatchedCnt < EP_WATCHED_MAX ? g_epWatchedCnt : EP_WATCHED_MAX - 1;
      for (int i = move; i > 0; i--) g_epWatched[i] = g_epWatched[i - 1];
      if (g_epWatchedCnt < EP_WATCHED_MAX) g_epWatchedCnt++;
    }
    g_epWatched[0] = h;
    ep_watch_save();
  } else if (found >= 0) {
    for (int i = found; i + 1 < g_epWatchedCnt; i++) g_epWatched[i] = g_epWatched[i + 1];
    g_epWatchedCnt--;
    ep_watch_save();
  }
}

static inline int ep_toggle_watched(const char *streamUrl) {
  int next = !ep_is_watched(streamUrl);
  ep_mark_watched(streamUrl, next);
  return next;
}

#endif
