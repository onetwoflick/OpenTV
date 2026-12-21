#ifndef OPENTV_RATINGS_H
#define OPENTV_RATINGS_H

#include <stdint.h>
#ifndef OPENTV_RATINGS_FREESTANDING
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#endif

/* Pure helpers for validating, normalizing, caching and matching IMDb & TMDB ratings.
   Never confuses TMDB vote_average with IMDb ratings. Handles both numeric and string scores. */

#define RATING_SRC_NONE 0
#define RATING_SRC_TMDB 1
#define RATING_SRC_IMDB 2

#define RATING_CACHE_SLOTS 256
#define RATING_CACHE_TTL_MS 86400000u /* 24 hours */

typedef struct {
  char     imdbId[24];
  char     imdbRating[16];
  char     tmdbRating[16];
  int      year;
  uint32_t savedMs;
  uint64_t key;
  int      used;
  int      isSeries;
  int      hasAny;
} RatingCacheEntry;

typedef struct {
  RatingCacheEntry slots[RATING_CACHE_SLOTS];
  int              next;
} RatingCache;

static inline int ratings_valid_imdb_id(const char *s) {
  if (!s || s[0] != 't' || s[1] != 't') return 0;
  int digits = 0;
  for (const char *p = s + 2; *p; p++) {
    if (*p < '0' || *p > '9') return 0;
    digits++;
  }
  return digits >= 6 && digits <= 10;
}

static inline int ratings_format_num(double v, char *out, size_t cap) {
  if (!out || cap < 4) return 0;
  if (!(v >= 0.1 && v <= 10.0)) return 0; /* rejects 0, negatives, >10, NaN */
  /* Check Inf safely without math.h */
  if (v - v != 0.0) return 0;
  int tenths = (int)(v * 10.0 + 0.5);
  if (tenths < 1 || tenths > 100) return 0;
  int whole = tenths / 10;
  int frac = tenths % 10;
  if (whole >= 10) {
    if (cap < 5) return 0;
    out[0] = '1'; out[1] = '0'; out[2] = '.'; out[3] = '0'; out[4] = '\0';
  } else {
    out[0] = (char)('0' + whole);
    out[1] = '.';
    out[2] = (char)('0' + frac);
    out[3] = '\0';
  }
  return 1;
}

static inline int ratings_parse_string(const char *s, char *out, size_t cap) {
  if (!s || !out || cap < 4) return 0;
  while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
  if (!*s) return 0;
  /* Parse leading decimal number (allows trailing "/10" or whitespace). Rejects "N/A", "none", etc. */
  int hasDigit = 0;
  double val = 0.0;
  while (*s >= '0' && *s <= '9') {
    val = val * 10.0 + (double)(*s - '0');
    hasDigit = 1;
    s++;
    if (val > 10.0) return 0;
  }
  if (*s == '.') {
    s++;
    double scale = 0.1;
    while (*s >= '0' && *s <= '9') {
      val += (double)(*s - '0') * scale;
      scale *= 0.1;
      hasDigit = 1;
      s++;
    }
  }
  if (!hasDigit) return 0;
  while (*s == ' ' || *s == '\t') s++;
  if (*s == '/' && s[1] == '1' && s[2] == '0') {
    s += 3;
    while (*s == ' ' || *s == '\t') s++;
  }
  if (*s != '\0') return 0;
  return ratings_format_num(val, out, cap);
}

static inline uint64_t ratings_cache_key(int isSeries, const char *normTitle, int year) {
  uint64_t h = 14695981039346656037ULL;
  h ^= (uint64_t)(isSeries ? 'S' : 'M');
  h *= 1099511628211ULL;
  if (normTitle) {
    for (const unsigned char *p = (const unsigned char *)normTitle; *p; p++) {
      h ^= (uint64_t)(*p);
      h *= 1099511628211ULL;
    }
  }
  h ^= (uint64_t)(year > 0 ? year : 0);
  h *= 1099511628211ULL;
  return h ? h : 1ULL;
}

static inline const RatingCacheEntry *ratings_cache_get(const RatingCache *c, uint64_t key, uint32_t nowMs) {
  if (!c || key == 0) return NULL;
  for (int i = 0; i < RATING_CACHE_SLOTS; i++) {
    const RatingCacheEntry *e = &c->slots[i];
    if (e->used && e->key == key) {
      if ((uint32_t)(nowMs - e->savedMs) > RATING_CACHE_TTL_MS) return NULL;
      return e;
    }
  }
  return NULL;
}

static inline void ratings_cache_put(RatingCache *c, uint64_t key, int isSeries, int year,
                                     const char *imdbId, const char *imdbRating,
                                     const char *tmdbRating, uint32_t nowMs) {
  if (!c || key == 0) return;
  RatingCacheEntry *slot = NULL;
  for (int i = 0; i < RATING_CACHE_SLOTS; i++) {
    if (c->slots[i].used && c->slots[i].key == key) { slot = &c->slots[i]; break; }
  }
  if (!slot) {
    slot = &c->slots[c->next];
    c->next = (c->next + 1) % RATING_CACHE_SLOTS;
  }
  slot->key = key;
  slot->isSeries = isSeries ? 1 : 0;
  slot->year = year;
  slot->savedMs = nowMs;
  slot->used = 1;
  slot->imdbId[0] = '\0';
  slot->imdbRating[0] = '\0';
  slot->tmdbRating[0] = '\0';
  if (imdbId && ratings_valid_imdb_id(imdbId)) {
    size_t n = 0;
    while (imdbId[n] && n + 1 < sizeof(slot->imdbId)) { slot->imdbId[n] = imdbId[n]; n++; }
    slot->imdbId[n] = '\0';
  }
  if (imdbRating && imdbRating[0]) {
    size_t n = 0;
    while (imdbRating[n] && n + 1 < sizeof(slot->imdbRating)) { slot->imdbRating[n] = imdbRating[n]; n++; }
    slot->imdbRating[n] = '\0';
  }
  if (tmdbRating && tmdbRating[0]) {
    size_t n = 0;
    while (tmdbRating[n] && n + 1 < sizeof(slot->tmdbRating)) { slot->tmdbRating[n] = tmdbRating[n]; n++; }
    slot->tmdbRating[n] = '\0';
  }
  slot->hasAny = (slot->imdbRating[0] != '\0' || slot->tmdbRating[0] != '\0');
}

/* Picks the single best poster badge label ("IMDb 8.4" preferred over "TMDB 7.9"). Returns source enum. */
static inline int ratings_badge_text(const RatingCacheEntry *e, char *out, size_t cap) {
  if (!e || !out || cap < 12) return RATING_SRC_NONE;
  out[0] = '\0';
  if (e->imdbRating[0]) {
    const char *pfx = "IMDb ";
    size_t i = 0;
    while (pfx[i] && i + 1 < cap) { out[i] = pfx[i]; i++; }
    for (size_t j = 0; e->imdbRating[j] && i + 1 < cap; j++) out[i++] = e->imdbRating[j];
    out[i] = '\0';
    return RATING_SRC_IMDB;
  }
  if (e->tmdbRating[0]) {
    const char *pfx = "TMDB ";
    size_t i = 0;
    while (pfx[i] && i + 1 < cap) { out[i] = pfx[i]; i++; }
    for (size_t j = 0; e->tmdbRating[j] && i + 1 < cap; j++) out[i++] = e->tmdbRating[j];
    out[i] = '\0';
    return RATING_SRC_TMDB;
  }
  return RATING_SRC_NONE;
}

#endif
