#ifndef OPENTV_LINEUP_H
#define OPENTV_LINEUP_H

#include "core/xtream.h"
#include <stdint.h>
#ifndef OPENTV_LINEUP_FREESTANDING
#include <stdlib.h>
#include <string.h>
#endif

/* Compact, dynamically sized Live TV channel lineup backed by a single string arena.
   Replaces fixed 512-item OtvItem buffers (~6.7 KB each) with packed entries (~120-200 B typical),
   removing truncation while preserving exact positions, backup streams, filter boundaries and wraparound. */

typedef struct {
  uint32_t urlOff;
  uint32_t qualityOff;
  uint32_t feedOff;
} LineupStream;

typedef struct {
  uint32_t titleOff;
  uint32_t catOff;
  uint32_t logoOff;
  uint32_t urlOff;
  uint32_t streamStart;
  uint8_t  nstreams;
  uint8_t  activeStreamIdx;
  uint8_t  isXtream;
  long     streamId;
} LineupEntry;

typedef struct {
  LineupEntry  *entries;
  int           count;
  int           pos;
  LineupStream *streams;
  int           streamCount;
  int           streamCap;
  char         *arena;
  size_t        arenaLen;
  size_t        arenaCap;
} LiveLineup;

static inline int lineup_wrap(int pos, int count, int delta) {
  if (count <= 0) return 0;
  long long n = (long long)count;
  long long p = ((long long)pos + (long long)delta) % n;
  if (p < 0) p += n;
  return (int)p;
}

static inline int lineup_parse_number(int count, int num) {
  if (count <= 0 || num <= 0 || num > count) return -1;
  return num - 1;
}

static inline void lineup_clear(LiveLineup *l) {
  if (!l) return;
  free(l->entries);
  free(l->streams);
  free(l->arena);
  memset(l, 0, sizeof *l);
}

static inline int lineup_arena_put(LiveLineup *l, const char *s, uint32_t *outOff) {
  if (!s || !*s) { *outOff = 0; return 1; } /* offset 0 is always '\0' */
  size_t slen = strlen(s) + 1;
  if (l->arenaLen + slen > (size_t)UINT32_MAX) return 0;
  if (l->arenaLen + slen > l->arenaCap) {
    size_t ncap = l->arenaCap ? l->arenaCap * 2 : 4096;
    while (ncap < l->arenaLen + slen) {
      if (ncap > (size_t)UINT32_MAX / 2) { ncap = l->arenaLen + slen; break; }
      ncap *= 2;
    }
    char *na = (char *)realloc(l->arena, ncap);
    if (!na) return 0;
    l->arena = na;
    l->arenaCap = ncap;
  }
  *outOff = (uint32_t)l->arenaLen;
  memcpy(l->arena + l->arenaLen, s, slen);
  l->arenaLen += slen;
  return 1;
}

static inline int lineup_stream_push(LiveLineup *l, const OtvStream *st) {
  if (l->streamCount >= l->streamCap) {
    int ncap = l->streamCap ? l->streamCap * 2 : 64;
    if (ncap <= l->streamCount) ncap = l->streamCount + 64;
    LineupStream *ns = (LineupStream *)realloc(l->streams, (size_t)ncap * sizeof(LineupStream));
    if (!ns) return 0;
    l->streams = ns;
    l->streamCap = ncap;
  }
  LineupStream ls;
  if (!lineup_arena_put(l, st->url, &ls.urlOff) ||
      !lineup_arena_put(l, st->quality, &ls.qualityOff) ||
      !lineup_arena_put(l, st->feed, &ls.feedOff)) {
    return 0;
  }
  l->streams[l->streamCount++] = ls;
  return 1;
}

/* Build lineup from source[indices[i]] (when indices != NULL) or source[i] (when indices == NULL).
   Returns 1 on success, 0 on invalid input or OOM (leaving l cleanly empty). */
static inline int lineup_build(LiveLineup *l, const OtvItem *source, const int *indices,
                               int count, int pos) {
  lineup_clear(l);
  if (!source || count <= 0) return 0;

  l->entries = (LineupEntry *)calloc((size_t)count, sizeof(LineupEntry));
  if (!l->entries) return 0;

  /* Reserve offset 0 for the shared empty string */
  l->arena = (char *)malloc(4096);
  if (!l->arena) { lineup_clear(l); return 0; }
  l->arenaCap = 4096;
  l->arena[0] = '\0';
  l->arenaLen = 1;

  for (int i = 0; i < count; i++) {
    int srcIdx = indices ? indices[i] : i;
    if (srcIdx < 0) { lineup_clear(l); return 0; }
    const OtvItem *it = &source[srcIdx];
    LineupEntry *e = &l->entries[i];

    if (!lineup_arena_put(l, it->title, &e->titleOff) ||
        !lineup_arena_put(l, it->category, &e->catOff) ||
        !lineup_arena_put(l, it->logo, &e->logoOff) ||
        !lineup_arena_put(l, it->streamUrl, &e->urlOff)) {
      lineup_clear(l);
      return 0;
    }

    int ns = it->nstreams;
    if (ns < 0) ns = 0;
    if (ns > 6) ns = 6;
    e->streamStart = (uint32_t)l->streamCount;
    e->nstreams = (uint8_t)ns;
    int act = it->activeStreamIdx;
    e->activeStreamIdx = (act >= 0 && act < ns) ? (uint8_t)act : 0;
    e->isXtream = it->isXtream ? 1 : 0;
    e->streamId = it->streamId;

    for (int s = 0; s < ns; s++) {
      if (!lineup_stream_push(l, &it->streams[s])) {
        lineup_clear(l);
        return 0;
      }
    }
  }

  l->count = count;
  l->pos = (pos >= 0 && pos < count) ? pos : 0;
  return 1;
}

static inline int lineup_load_item(const LiveLineup *l, int idx, OtvItem *out) {
  if (!l || !out || !l->entries || !l->arena || idx < 0 || idx >= l->count) return 0;
  const LineupEntry *e = &l->entries[idx];
  memset(out, 0, sizeof *out);
  strncpy(out->title,     l->arena + e->titleOff, sizeof out->title - 1);
  strncpy(out->category,  l->arena + e->catOff,   sizeof out->category - 1);
  strncpy(out->logo,      l->arena + e->logoOff,  sizeof out->logo - 1);
  strncpy(out->streamUrl, l->arena + e->urlOff,   sizeof out->streamUrl - 1);
  out->isXtream = e->isXtream;
  out->streamId = e->streamId;
  out->nstreams = e->nstreams;
  out->activeStreamIdx = e->activeStreamIdx;
  for (int s = 0; s < (int)e->nstreams && s < 6; s++) {
    const LineupStream *ls = &l->streams[e->streamStart + (uint32_t)s];
    strncpy(out->streams[s].url,     l->arena + ls->urlOff,     sizeof out->streams[s].url - 1);
    strncpy(out->streams[s].quality, l->arena + ls->qualityOff, sizeof out->streams[s].quality - 1);
    strncpy(out->streams[s].feed,    l->arena + ls->feedOff,    sizeof out->streams[s].feed - 1);
  }
  return 1;
}

#endif
