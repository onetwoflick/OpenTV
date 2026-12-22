#include "core/cw.h"
#include "core/store.h"
#include "cJSON.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static OtvCwItem g_cw[CW_MAX];
static int       g_cw_cnt = 0;
static int       g_cw_loaded = 0;

static void cw_load_once(void) {
  if (g_cw_loaded) return;
  g_cw_loaded = 1;
  g_cw_cnt = 0;
  const char *raw = store_get("cw_list", "");
  if (!raw || !*raw) return;
  cJSON *arr = cJSON_Parse(raw);
  if (!arr || !cJSON_IsArray(arr)) { if (arr) cJSON_Delete(arr); return; }
  cJSON *el;
  cJSON_ArrayForEach(el, arr) {
    if (g_cw_cnt >= CW_MAX) break;
    cJSON *u = cJSON_GetObjectItem(el, "u");
    cJSON *t = cJSON_GetObjectItem(el, "t");
    if (!cJSON_IsString(u) || !cJSON_IsString(t) || !*u->valuestring) continue;
    OtvCwItem *it = &g_cw[g_cw_cnt++];
    memset(it, 0, sizeof *it);
    snprintf(it->streamUrl, sizeof it->streamUrl, "%s", u->valuestring);
    snprintf(it->title, sizeof it->title, "%s", t->valuestring);
    cJSON *l = cJSON_GetObjectItem(el, "l");
    cJSON *c = cJSON_GetObjectItem(el, "c");
    cJSON *r = cJSON_GetObjectItem(el, "r");
    cJSON *p = cJSON_GetObjectItem(el, "p");
    cJSON *d = cJSON_GetObjectItem(el, "d");
    cJSON *s = cJSON_GetObjectItem(el, "s");
    cJSON *sid = cJSON_GetObjectItem(el, "sid");
    cJSON *id = cJSON_GetObjectItem(el, "id");
    if (cJSON_IsString(l)) snprintf(it->logo, sizeof it->logo, "%s", l->valuestring);
    if (cJSON_IsString(c)) snprintf(it->category, sizeof it->category, "%s", c->valuestring);
    if (cJSON_IsString(r)) snprintf(it->releaseDate, sizeof it->releaseDate, "%s", r->valuestring);
    it->posSec = cJSON_IsNumber(p) ? p->valuedouble : 0.0;
    it->durSec = cJSON_IsNumber(d) ? d->valuedouble : 0.0;
    it->isSeries = cJSON_IsNumber(s) ? (int)s->valuedouble : 0;
    it->seriesId = cJSON_IsNumber(sid) ? (long)sid->valuedouble : 0;
    it->streamId = cJSON_IsNumber(id) ? (long)id->valuedouble : 0;
  }
  cJSON_Delete(arr);
}

static void cw_persist(void) {
  cJSON *arr = cJSON_CreateArray();
  for (int i = 0; i < g_cw_cnt; i++) {
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "u", g_cw[i].streamUrl);
    cJSON_AddStringToObject(o, "t", g_cw[i].title);
    cJSON_AddStringToObject(o, "l", g_cw[i].logo);
    cJSON_AddStringToObject(o, "c", g_cw[i].category);
    cJSON_AddStringToObject(o, "r", g_cw[i].releaseDate);
    cJSON_AddNumberToObject(o, "p", g_cw[i].posSec);
    cJSON_AddNumberToObject(o, "d", g_cw[i].durSec);
    cJSON_AddNumberToObject(o, "s", g_cw[i].isSeries);
    if (g_cw[i].seriesId > 0) cJSON_AddNumberToObject(o, "sid", (double)g_cw[i].seriesId);
    if (g_cw[i].streamId > 0) cJSON_AddNumberToObject(o, "id", (double)g_cw[i].streamId);
    cJSON_AddItemToArray(arr, o);
  }
  char *s = cJSON_PrintUnformatted(arr);
  cJSON_Delete(arr);
  if (s) {
    store_set("cw_list", s);
    free(s);
  }
}

int cw_count(void) {
  cw_load_once();
  return g_cw_cnt;
}

const OtvCwItem *cw_get(int idx) {
  cw_load_once();
  if (idx < 0 || idx >= g_cw_cnt) return NULL;
  return &g_cw[idx];
}

const OtvCwItem *cw_find(const char *streamUrl) {
  cw_load_once();
  if (!streamUrl || !*streamUrl) return NULL;
  for (int i = 0; i < g_cw_cnt; i++) {
    if (strcmp(g_cw[i].streamUrl, streamUrl) == 0) return &g_cw[i];
  }
  return NULL;
}

void cw_save(const OtvItem *item, const char *streamUrl, double posSec, double durSec) {
  cw_load_once();
  if (!item || !streamUrl || !*streamUrl) return;
  if (posSec < 10.0) return;
  if (durSec > 60.0 && posSec > durSec * 0.94) {
    cw_remove(streamUrl);
    return;
  }

  char baseNew[192] = "";
  if (item->isSeries) {
    snprintf(baseNew, sizeof baseNew, "%s", item->title);
    char *sep = strstr(baseNew, " - S");
    if (sep && sep > baseNew) *sep = 0;
  }
  int found = -1;
  for (int i = 0; i < g_cw_cnt; i++) {
    if (strcmp(g_cw[i].streamUrl, streamUrl) == 0) { found = i; break; }
    if (item->isSeries && g_cw[i].isSeries && baseNew[0]) {
      char baseOld[192];
      snprintf(baseOld, sizeof baseOld, "%s", g_cw[i].title);
      char *sep2 = strstr(baseOld, " - S");
      if (sep2 && sep2 > baseOld) *sep2 = 0;
      if (strcmp(baseOld, baseNew) == 0) { found = i; break; }
    }
  }

  OtvCwItem entry;
  memset(&entry, 0, sizeof entry);
  snprintf(entry.streamUrl, sizeof entry.streamUrl, "%s", streamUrl);
  snprintf(entry.title, sizeof entry.title, "%s", item->title);
  snprintf(entry.logo, sizeof entry.logo, "%s", item->logo);
  snprintf(entry.category, sizeof entry.category, "%s", item->category);
  snprintf(entry.releaseDate, sizeof entry.releaseDate, "%s", item->releaseDate);
  entry.posSec = posSec;
  entry.durSec = durSec;
  entry.isSeries = item->isSeries;
  entry.seriesId = item->seriesId;
  entry.streamId = item->streamId;

  if (found >= 0) {
    for (int i = found; i > 0; i--) g_cw[i] = g_cw[i - 1];
    g_cw[0] = entry;
  } else {
    int move = g_cw_cnt < CW_MAX ? g_cw_cnt : CW_MAX - 1;
    for (int i = move; i > 0; i--) g_cw[i] = g_cw[i - 1];
    g_cw[0] = entry;
    if (g_cw_cnt < CW_MAX) g_cw_cnt++;
  }
  cw_persist();
}

void cw_remove(const char *streamUrl) {
  cw_load_once();
  if (!streamUrl || !*streamUrl) return;
  for (int i = 0; i < g_cw_cnt; i++) {
    if (strcmp(g_cw[i].streamUrl, streamUrl) == 0) {
      for (int j = i; j < g_cw_cnt - 1; j++) g_cw[j] = g_cw[j + 1];
      g_cw_cnt--;
      cw_persist();
      return;
    }
  }
}
