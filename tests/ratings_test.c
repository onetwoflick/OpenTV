#include <stddef.h>
#include <stdint.h>

void *memset(void *dst, int c, size_t n) {
  unsigned char *p = (unsigned char *)dst;
  while (n--) *p++ = (unsigned char)c;
  return dst;
}

static int streq(const char *a, const char *b) {
  size_t i = 0;
  while (a[i] && b[i]) {
    if (a[i] != b[i]) return 0;
    i++;
  }
  return a[i] == b[i];
}

#include "core/ratings.h"

static int check(int cond, int code) { return cond ? 0 : code; }

static RatingCache g_cache;

int run_ratings_tests(void) {
  char buf[32];
  int rc = 0;

  /* 1. IMDb ID validation */
  if ((rc = check(ratings_valid_imdb_id("tt0133093") == 1, 1))) return rc;
  if ((rc = check(ratings_valid_imdb_id("tt10048342") == 1, 2))) return rc;
  if ((rc = check(ratings_valid_imdb_id("") == 0, 3))) return rc;
  if ((rc = check(ratings_valid_imdb_id("tt12345") == 0, 4))) return rc;
  if ((rc = check(ratings_valid_imdb_id("tt013309a") == 0, 5))) return rc;
  if ((rc = check(ratings_valid_imdb_id("nm0000206") == 0, 6))) return rc;
  if ((rc = check(ratings_valid_imdb_id("tmdb:603") == 0, 7))) return rc;

  /* 2. Numeric score formatting */
  if ((rc = check(ratings_format_num(8.4, buf, sizeof buf) == 1 && streq(buf, "8.4"), 10))) return rc;
  if ((rc = check(ratings_format_num(7.0, buf, sizeof buf) == 1 && streq(buf, "7.0"), 11))) return rc;
  if ((rc = check(ratings_format_num(10.0, buf, sizeof buf) == 1 && streq(buf, "10.0"), 12))) return rc;
  if ((rc = check(ratings_format_num(7.56, buf, sizeof buf) == 1 && streq(buf, "7.6"), 13))) return rc;
  if ((rc = check(ratings_format_num(0.0, buf, sizeof buf) == 0, 14))) return rc;
  if ((rc = check(ratings_format_num(-2.5, buf, sizeof buf) == 0, 15))) return rc;
  if ((rc = check(ratings_format_num(10.1, buf, sizeof buf) == 0, 16))) return rc;
  double nan = 0.0 / 0.0;
  double inf = 1.0 / 0.0;
  if ((rc = check(ratings_format_num(nan, buf, sizeof buf) == 0, 17))) return rc;
  if ((rc = check(ratings_format_num(inf, buf, sizeof buf) == 0, 18))) return rc;

  /* 3. String score parsing */
  if ((rc = check(ratings_parse_string("8.4", buf, sizeof buf) == 1 && streq(buf, "8.4"), 20))) return rc;
  if ((rc = check(ratings_parse_string("  7.5  ", buf, sizeof buf) == 1 && streq(buf, "7.5"), 21))) return rc;
  if ((rc = check(ratings_parse_string("8", buf, sizeof buf) == 1 && streq(buf, "8.0"), 22))) return rc;
  if ((rc = check(ratings_parse_string("7.5/10", buf, sizeof buf) == 1 && streq(buf, "7.5"), 23))) return rc;
  if ((rc = check(ratings_parse_string("10", buf, sizeof buf) == 1 && streq(buf, "10.0"), 24))) return rc;
  if ((rc = check(ratings_parse_string("", buf, sizeof buf) == 0, 25))) return rc;
  if ((rc = check(ratings_parse_string("N/A", buf, sizeof buf) == 0, 26))) return rc;
  if ((rc = check(ratings_parse_string("0.0", buf, sizeof buf) == 0, 27))) return rc;
  if ((rc = check(ratings_parse_string("11.0", buf, sizeof buf) == 0, 28))) return rc;
  if ((rc = check(ratings_parse_string("7.5abc", buf, sizeof buf) == 0, 29))) return rc;

  /* 4. Cache separation (movie vs series, year, TTL, wraparound, negative cache, ring wrap) */
  memset(&g_cache, 0, sizeof g_cache);
  uint64_t km = ratings_cache_key(0, "the matrix", 1999);
  uint64_t ks = ratings_cache_key(1, "the matrix", 1999);
  uint64_t ky = ratings_cache_key(0, "the matrix", 2000);
  if ((rc = check(km != ks && km != ky, 30))) return rc;

  ratings_cache_put(&g_cache, km, 0, 1999, "tt0133093", "8.7", "8.2", 1000);
  const RatingCacheEntry *e = ratings_cache_get(&g_cache, km, 5000);
  if ((rc = check(e != NULL && streq(e->imdbId, "tt0133093") && streq(e->imdbRating, "8.7") && streq(e->tmdbRating, "8.2"), 31))) return rc;
  if ((rc = check(ratings_cache_get(&g_cache, ks, 5000) == NULL, 32))) return rc;
  if ((rc = check(ratings_cache_get(&g_cache, km, 1000 + RATING_CACHE_TTL_MS + 1) == NULL, 33))) return rc;

  /* Wraparound timestamp safety */
  ratings_cache_put(&g_cache, ks, 1, 2024, "tt1234567", "", "7.9", 0xFFFFF000u);
  e = ratings_cache_get(&g_cache, ks, 1000u);
  if ((rc = check(e != NULL && streq(e->tmdbRating, "7.9") && e->imdbRating[0] == '\0', 34))) return rc;

  /* 5. Poster badge priority & labels */
  e = ratings_cache_get(&g_cache, km, 5000);
  if ((rc = check(ratings_badge_text(e, buf, sizeof buf) == RATING_SRC_IMDB && streq(buf, "IMDb 8.7"), 40))) return rc;
  e = ratings_cache_get(&g_cache, ks, 1000u);
  if ((rc = check(ratings_badge_text(e, buf, sizeof buf) == RATING_SRC_TMDB && streq(buf, "TMDB 7.9"), 41))) return rc;

  /* Negative cache entry (missing ratings) */
  uint64_t kn = ratings_cache_key(0, "unknown title", 2025);
  ratings_cache_put(&g_cache, kn, 0, 2025, NULL, NULL, NULL, 1000);
  e = ratings_cache_get(&g_cache, kn, 2000);
  if ((rc = check(e != NULL && e->hasAny == 0 && ratings_badge_text(e, buf, sizeof buf) == RATING_SRC_NONE, 42))) return rc;

  /* Ring wrap past 256 slots */
  for (int i = 0; i < 270; i++) {
    ratings_cache_put(&g_cache, ratings_cache_key(0, "film", 1900 + i), 0, 1900 + i, NULL, "7.1", NULL, 1000);
  }
  if ((rc = check(ratings_cache_get(&g_cache, ratings_cache_key(0, "film", 1900 + 269), 1000) != NULL, 43))) return rc;
  if ((rc = check(ratings_cache_get(&g_cache, ratings_cache_key(0, "film", 1900), 1000) == NULL, 44))) return rc;

  return 0;
}
