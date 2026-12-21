#ifndef OTV_TMDB_H
#define OTV_TMDB_H

#include "core/json.h"

typedef struct {
  int id;
  char name[128];
  char character[128];
  char profileUrl[512];
} TmdbCast;

typedef struct {
  int id;
  int isSeries;
  char imdbId[24];
  char imdbRating[16];
  char tmdbRating[16];
  char title[256];
  char overview[2048];
  char genres[256];
  char runtime[32];
  char rating[16]; /* convenience copy: imdbRating if present, else tmdbRating */
  int year;
  char posterUrl[512];
  char backdropUrl[512];
  TmdbCast cast[16];
  int ncast;
} TmdbMovieDetails;

typedef struct {
  int id;
  char name[128];
  char profileUrl[512];
  char knownFor[256];
  float popularity;
} TmdbActor;

void tmdb_init(void);
void tmdb_set_api_key(const char *key);
const char *tmdb_api_key(void);
int tmdb_is_host(const char *url);

void tmdb_fetch_movie(const char *title, int year, const char *lang,
                      void (*cb)(const TmdbMovieDetails *det, void *ud), void *ud);
void tmdb_fetch_series(const char *title, int year, const char *lang,
                       void (*cb)(const TmdbMovieDetails *det, void *ud), void *ud);
/* Instant cache-only lookup for optional poster badges (returns RATING_SRC_* enum). */
int tmdb_cached_badge(const char *title, int year, int isSeries, char *out, size_t cap);

void tmdb_search_actor(const char *query,
                       void (*cb)(const TmdbActor *actors, int n, void *ud), void *ud);
void tmdb_actor_credits(int personId,
                        void (*cb)(const cJSON *credits, void *ud), void *ud);

#endif
