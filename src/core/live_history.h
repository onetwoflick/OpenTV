#ifndef OPENTV_LIVE_HISTORY_H
#define OPENTV_LIVE_HISTORY_H

#include "core/store.h"
#include "core/xtream.h"
#include "cJSON.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Lightweight persistent Favourites & Recent Live TV channels.
   Uses existing store_get/store_set keys ("live_favs", "live_recents") with zero schema break. */

#define LH_MAX_FAVS    32
#define LH_MAX_RECENTS 12

typedef struct {
  char title[128];
  char category[96];
  char logo[512];
  char streamUrl[OTV_URL_MAX];
  long streamId;
  int  isFav;
} LiveHistItem;

static LiveHistItem g_favs[LH_MAX_FAVS];
static int          g_favCnt = 0;
static LiveHistItem g_recents[LH_MAX_RECENTS];
static int          g_recCnt = 0;
static int          g_lhLoaded = 0;

static void lh_load_arr(const char *key, LiveHistItem *dst, int *cnt, int max, int isFav) {
  *cnt = 0;
  const char *raw = store_get(key, "");
  if (!raw || !*raw) return;
  cJSON *arr = cJSON_Parse(raw);
  if (!arr || !cJSON_IsArray(arr)) { if (arr) cJSON_Delete(arr); return; }
  cJSON *el;
  cJSON_ArrayForEach(el, arr) {
    if (*cnt >= max) break;
    cJSON *u = cJSON_GetObjectItem(el, "u");
    cJSON *t = cJSON_GetObjectItem(el, "t");
    if (!cJSON_IsString(u) || !cJSON_IsString(t) || !*u->valuestring) continue;
    LiveHistItem *it = &dst[(*cnt)++];
    memset(it, 0, sizeof *it);
    snprintf(it->streamUrl, sizeof it->streamUrl, "%s", u->valuestring);
    snprintf(it->title, sizeof it->title, "%s", t->valuestring);
    cJSON *c = cJSON_GetObjectItem(el, "c");
    cJSON *l = cJSON_GetObjectItem(el, "l");
    cJSON *id = cJSON_GetObjectItem(el, "id");
    if (cJSON_IsString(c)) snprintf(it->category, sizeof it->category, "%s", c->valuestring);
    if (cJSON_IsString(l)) snprintf(it->logo, sizeof it->logo, "%s", l->valuestring);
    it->streamId = cJSON_IsNumber(id) ? (long)id->valuedouble : 0;
    it->isFav = isFav;
  }
  cJSON_Delete(arr);
}

static void lh_save_arr(const char *key, const LiveHistItem *src, int cnt) {
  cJSON *arr = cJSON_CreateArray();
  for (int i = 0; i < cnt; i++) {
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "u", src[i].streamUrl);
    cJSON_AddStringToObject(o, "t", src[i].title);
    cJSON_AddStringToObject(o, "c", src[i].category);
    cJSON_AddStringToObject(o, "l", src[i].logo);
    cJSON_AddNumberToObject(o, "id", (double)src[i].streamId);
    cJSON_AddItemToArray(arr, o);
  }
  char *s = cJSON_PrintUnformatted(arr);
  cJSON_Delete(arr);
  if (s) {
    store_set(key, s);
    free(s);
  }
}

static inline void lh_ensure(void) {
  if (g_lhLoaded) return;
  g_lhLoaded = 1;
  lh_load_arr("live_favs", g_favs, &g_favCnt, LH_MAX_FAVS, 1);
  lh_load_arr("live_recents", g_recents, &g_recCnt, LH_MAX_RECENTS, 0);
}

static inline int lh_is_fav(const char *streamUrl) {
  lh_ensure();
  if (!streamUrl || !*streamUrl) return 0;
  for (int i = 0; i < g_favCnt; i++) {
    if (strcmp(g_favs[i].streamUrl, streamUrl) == 0) return 1;
  }
  return 0;
}

static inline int lh_toggle_fav(const OtvItem *item, const char *streamUrl) {
  lh_ensure();
  if (!item || !streamUrl || !*streamUrl) return 0;
  for (int i = 0; i < g_favCnt; i++) {
    if (strcmp(g_favs[i].streamUrl, streamUrl) == 0) {
      for (int j = i; j + 1 < g_favCnt; j++) g_favs[j] = g_favs[j + 1];
      g_favCnt--;
      lh_save_arr("live_favs", g_favs, g_favCnt);
      return 0;
    }
  }
  int move = g_favCnt < LH_MAX_FAVS ? g_favCnt : LH_MAX_FAVS - 1;
  for (int i = move; i > 0; i--) g_favs[i] = g_favs[i - 1];
  memset(&g_favs[0], 0, sizeof g_favs[0]);
  snprintf(g_favs[0].streamUrl, sizeof g_favs[0].streamUrl, "%s", streamUrl);
  snprintf(g_favs[0].title, sizeof g_favs[0].title, "%s", item->title);
  snprintf(g_favs[0].category, sizeof g_favs[0].category, "%s", item->category);
  snprintf(g_favs[0].logo, sizeof g_favs[0].logo, "%s", item->logo);
  g_favs[0].streamId = item->streamId;
  g_favs[0].isFav = 1;
  if (g_favCnt < LH_MAX_FAVS) g_favCnt++;
  lh_save_arr("live_favs", g_favs, g_favCnt);
  return 1;
}

static inline void lh_record_recent(const OtvItem *item, const char *streamUrl) {
  lh_ensure();
  if (!item || !streamUrl || !*streamUrl) return;
  int found = -1;
  for (int i = 0; i < g_recCnt; i++) {
    if (strcmp(g_recents[i].streamUrl, streamUrl) == 0) { found = i; break; }
  }
  if (found == 0) return; /* already first, avoid unnecessary disk write */
  LiveHistItem entry;
  memset(&entry, 0, sizeof entry);
  snprintf(entry.streamUrl, sizeof entry.streamUrl, "%s", streamUrl);
  snprintf(entry.title, sizeof entry.title, "%s", item->title);
  snprintf(entry.category, sizeof entry.category, "%s", item->category);
  snprintf(entry.logo, sizeof entry.logo, "%s", item->logo);
  entry.streamId = item->streamId;
  if (found > 0) {
    for (int i = found; i > 0; i--) g_recents[i] = g_recents[i - 1];
  } else {
    int move = g_recCnt < LH_MAX_RECENTS ? g_recCnt : LH_MAX_RECENTS - 1;
    for (int i = move; i > 0; i--) g_recents[i] = g_recents[i - 1];
    if (g_recCnt < LH_MAX_RECENTS) g_recCnt++;
  }
  g_recents[0] = entry;
  lh_save_arr("live_recents", g_recents, g_recCnt);
}

static inline int lh_remove_recent(const char *streamUrl) {
  lh_ensure();
  if (!streamUrl || !*streamUrl) return 0;
  for (int i = 0; i < g_recCnt; i++) {
    if (strcmp(g_recents[i].streamUrl, streamUrl) == 0) {
      for (int j = i; j + 1 < g_recCnt; j++) g_recents[j] = g_recents[j + 1];
      g_recCnt--;
      lh_save_arr("live_recents", g_recents, g_recCnt);
      return 1;
    }
  }
  return 0;
}

static inline int lh_home_count(void) {
  lh_ensure();
  return g_favCnt + g_recCnt;
}

static inline const LiveHistItem *lh_home_get(int idx) {
  lh_ensure();
  if (idx < 0) return NULL;
  if (idx < g_favCnt) return &g_favs[idx];
  int ri = idx - g_favCnt;
  if (ri < g_recCnt) return &g_recents[ri];
  return NULL;
}

#endif
