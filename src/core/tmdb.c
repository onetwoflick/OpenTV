#include "core/tmdb.h"
#include "core/net.h"
#include "core/store.h"
#include "core/xtream.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define TMDB_BASE "https://api.themoviedb.org/3"
#define TMDB_IMG  "https://image.tmdb.org/t/p"

static char customKey[128];

void tmdb_init(void) {
  const char *k = store_get("tmdbKey", "");
  if (k && *k) snprintf(customKey, sizeof customKey, "%s", k);
}

void tmdb_set_api_key(const char *key) {
  if (key && *key) {
    snprintf(customKey, sizeof customKey, "%s", key);
    store_set("tmdbKey", customKey);
  } else {
    customKey[0] = 0;
    store_remove("tmdbKey");
  }
}

const char *tmdb_api_key(void) {
  if (customKey[0]) return customKey;
  return "8476a7ab80ad76f0936744df0430e67c";
}

int tmdb_is_host(const char *url) {
  if (!url) return 0;
  return strstr(url, "themoviedb.org") != NULL || strstr(url, "image.tmdb.org") != NULL;
}

static void url_enc(const char *in, char *out, size_t cap) {
  static const char HEX[] = "0123456789ABCDEF";
  size_t o = 0;
  for (const unsigned char *p = (const unsigned char *)in; *p && o + 4 < cap; p++) {
    if (isalnum(*p) || *p == '-' || *p == '_' || *p == '.' || *p == '~') out[o++] = (char)*p;
    else { out[o++] = '%'; out[o++] = HEX[(*p >> 4) & 15]; out[o++] = HEX[*p & 15]; }
  }
  out[o] = 0;
}

static int extract_trailing_year(const char *s, char *stripped, size_t cap) {
  snprintf(stripped, cap, "%s", s ? s : "");
  size_t n = strlen(stripped);
  while (n > 0 && stripped[n - 1] == ' ') stripped[--n] = 0;
  int yr = 0;
  /* Strip trailing " (YYYY)" */
  if (n >= 7 && stripped[n - 1] == ')' && stripped[n - 6] == '(' &&
      isdigit((unsigned char)stripped[n - 5]) && isdigit((unsigned char)stripped[n - 4]) &&
      isdigit((unsigned char)stripped[n - 3]) && isdigit((unsigned char)stripped[n - 2])) {
    yr = atoi(stripped + n - 5);
    if (yr >= 1900 && yr <= 2035) {
      n -= 6;
      while (n > 0 && (stripped[n - 1] == ' ' || stripped[n - 1] == '-')) stripped[--n] = 0;
    } else yr = 0;
  }
  /* Strip trailing " - YYYY" or " YYYY" */
  n = strlen(stripped);
  if (!yr && n >= 6 &&
      isdigit((unsigned char)stripped[n - 4]) && isdigit((unsigned char)stripped[n - 3]) &&
      isdigit((unsigned char)stripped[n - 2]) && isdigit((unsigned char)stripped[n - 1]) &&
      (stripped[n - 5] == ' ' || stripped[n - 5] == '-')) {
    int y = atoi(stripped + n - 4);
    if (y >= 1900 && y <= 2035) {
      yr = y;
      n -= 4;
      while (n > 0 && (stripped[n - 1] == ' ' || stripped[n - 1] == '-' || stripped[n - 1] == '|')) stripped[--n] = 0;
    }
  }
  return yr;
}

static void norm_title(const char *raw, char *out, size_t cap) {
  char clean[256], noYear[256];
  xtream_clean_title(raw, clean, sizeof clean);
  extract_trailing_year(clean, noYear, sizeof noYear);
  size_t o = 0;
  int space = 1;
  for (const char *p = noYear; *p && o + 1 < cap; p++) {
    unsigned char c = (unsigned char)*p;
    if (isalnum(c)) {
      out[o++] = (char)tolower(c);
      space = 0;
    } else if (!space) {
      out[o++] = ' ';
      space = 1;
    }
  }
  if (o > 0 && out[o - 1] == ' ') o--;
  out[o] = 0;
}

/* ---- Fetch Movie Details ---- */
typedef struct {
  char clean[256];
  int year;
  int retriedNoYear;
  char lang[16];
  void (*cb)(const TmdbMovieDetails *det, void *ud);
  void *ud;
} MovieReq;

static void on_movie_detail(int st, const unsigned char *body, size_t len, void *ud) {
  (void)len;
  MovieReq *r = ud;
  if (st < 200 || st >= 300 || !body) {
    if (r->cb) r->cb(NULL, r->ud);
    free(r);
    return;
  }
  cJSON *d = net_json(body);
  if (!d) {
    if (r->cb) r->cb(NULL, r->ud);
    free(r);
    return;
  }

  TmdbMovieDetails det;
  memset(&det, 0, sizeof det);
  det.id = js_int(d, "id", 0);
  snprintf(det.title, sizeof det.title, "%s", js_str(d, "title", js_str(d, "original_title", r->clean)));
  snprintf(det.overview, sizeof det.overview, "%s", js_str(d, "overview", "No synopsis available."));

  const char *rd = js_str(d, "release_date", "");
  if (strlen(rd) >= 4) det.year = atoi(rd);
  int rt = js_int(d, "runtime", 0);
  if (rt > 0) snprintf(det.runtime, sizeof det.runtime, "%d min", rt);
  double va = js_num(d, "vote_average", 0);
  if (va > 0) snprintf(det.rating, sizeof det.rating, "%.1f", va);

  const cJSON *gs = js_arr(d, "genres"), *g;
  cJSON_ArrayForEach(g, gs) {
    const char *gn = js_str(g, "name", "");
    if (*gn) {
      if (det.genres[0]) strncat(det.genres, " \xc2\xb7 ", sizeof det.genres - strlen(det.genres) - 1);
      strncat(det.genres, gn, sizeof det.genres - strlen(det.genres) - 1);
    }
  }

  const char *pp = js_str(d, "poster_path", "");
  if (*pp) snprintf(det.posterUrl, sizeof det.posterUrl, TMDB_IMG "/w500%s", pp);
  const char *bp = js_str(d, "backdrop_path", "");
  if (*bp) snprintf(det.backdropUrl, sizeof det.backdropUrl, TMDB_IMG "/w1280%s", bp);

  const cJSON *cr = js_obj(d, "credits");
  const cJSON *castArr = cr ? js_arr(cr, "cast") : NULL;
  const cJSON *c;
  cJSON_ArrayForEach(c, castArr) {
    if (det.ncast >= 16) break;
    TmdbCast *tc = &det.cast[det.ncast++];
    tc->id = js_int(c, "id", 0);
    snprintf(tc->name, sizeof tc->name, "%s", js_str(c, "name", ""));
    snprintf(tc->character, sizeof tc->character, "%s", js_str(c, "character", ""));
    const char *cp = js_str(c, "profile_path", "");
    if (*cp) snprintf(tc->profileUrl, sizeof tc->profileUrl, TMDB_IMG "/w185%s", cp);
  }

  net_json_free(d);
  if (r->cb) r->cb(&det, r->ud);
  free(r);
}

static void on_cinemeta_meta(int st, const unsigned char *body, size_t len, void *ud) {
  (void)len;
  MovieReq *r = ud;
  if (st < 200 || st >= 300 || !body) {
    if (r->cb) r->cb(NULL, r->ud);
    free(r);
    return;
  }
  cJSON *j = net_json(body);
  const cJSON *m = j ? js_obj(j, "meta") : NULL;
  if (!m) {
    net_json_free(j);
    if (r->cb) r->cb(NULL, r->ud);
    free(r);
    return;
  }
  TmdbMovieDetails det;
  memset(&det, 0, sizeof det);
  det.id = 1;
  snprintf(det.title, sizeof det.title, "%s", js_str(m, "name", r->clean));
  snprintf(det.overview, sizeof det.overview, "%s", js_str(m, "description", "No synopsis available."));
  snprintf(det.runtime, sizeof det.runtime, "%s", js_str(m, "runtime", ""));
  snprintf(det.rating, sizeof det.rating, "%s", js_str(m, "imdbRating", ""));
  det.year = atoi(js_str(m, "releaseInfo", "0"));
  snprintf(det.posterUrl, sizeof det.posterUrl, "%s", js_str(m, "poster", ""));
  snprintf(det.backdropUrl, sizeof det.backdropUrl, "%s", js_str(m, "background", ""));
  const cJSON *gs = js_arr(m, "genres"), *g;
  cJSON_ArrayForEach(g, gs) {
    if (cJSON_IsString(g) && g->valuestring && g->valuestring[0]) {
      if (det.genres[0]) strncat(det.genres, " \xc2\xb7 ", sizeof det.genres - strlen(det.genres) - 1);
      strncat(det.genres, g->valuestring, sizeof det.genres - strlen(det.genres) - 1);
    }
  }
  const cJSON *cast = js_arr(m, "cast"), *c;
  cJSON_ArrayForEach(c, cast) {
    if (det.ncast >= 16) break;
    if (cJSON_IsString(c) && c->valuestring && c->valuestring[0]) {
      snprintf(det.cast[det.ncast++].name, sizeof det.cast[0].name, "%s", c->valuestring);
    }
  }
  net_json_free(j);
  if (r->cb) r->cb(&det, r->ud);
  free(r);
}

static void on_cinemeta_search(int st, const unsigned char *body, size_t len, void *ud) {
  (void)len;
  MovieReq *r = ud;
  if (st < 200 || st >= 300 || !body) {
    if (r->cb) r->cb(NULL, r->ud);
    free(r);
    return;
  }
  cJSON *j = net_json(body);
  const cJSON *metas = j ? js_arr(j, "metas") : NULL;
  const cJSON *first = metas ? cJSON_GetArrayItem(metas, 0) : NULL;
  const char *imdb = first ? js_str(first, "imdb_id", js_str(first, "id", "")) : "";
  char id[64];
  snprintf(id, sizeof id, "%s", imdb ? imdb : "");
  net_json_free(j);

  if (!id[0]) {
    if (r->cb) r->cb(NULL, r->ud);
    free(r);
    return;
  }
  char url[512];
  snprintf(url, sizeof url, "https://v3-cinemeta.strem.io/meta/movie/%s.json", id);
  net_get_timeout(url, 8000, on_cinemeta_meta, r);
}

static void on_movie_search(int st, const unsigned char *body, size_t len, void *ud) {
  (void)len;
  MovieReq *r = ud;
  if (st < 200 || st >= 300 || !body) {
    if (r->cb) r->cb(NULL, r->ud);
    free(r);
    return;
  }
  cJSON *j = net_json(body);
  const cJSON *res = j ? js_arr(j, "results") : NULL;
  int bestId = 0;
  int bestScore = -9999;

  const cJSON *m;
  cJSON_ArrayForEach(m, res) {
    int id = js_int(m, "id", 0);
    if (!id) continue;
    int sc = 0;
    char mt[256], mot[256];
    norm_title(js_str(m, "title", ""), mt, sizeof mt);
    norm_title(js_str(m, "original_title", ""), mot, sizeof mot);
    if (!strcmp(mt, r->clean) || !strcmp(mot, r->clean)) sc += 120;
    else if (strstr(mt, r->clean) || strstr(r->clean, mt)) sc += 40;
    else sc += 15; /* TMDB already ranked it as a search match */

    const char *rd = js_str(m, "release_date", "");
    int my = strlen(rd) >= 4 ? atoi(rd) : 0;
    if (r->year > 0 && my > 0) {
      if (my == r->year) sc += 90;
      else if (abs(my - r->year) == 1) sc += 40;
      else if (abs(my - r->year) > 3) sc -= 50;
    }

    const char *ol = js_str(m, "original_language", "");
    if (r->lang[0]) {
      if (!strcmp(ol, r->lang)) sc += 160;
      else if (!strcmp(r->lang, "ml")) sc -= 40;
    }
    if (sc > bestScore) { bestScore = sc; bestId = id; }
  }
  net_json_free(j);

  if (bestId <= 0 || bestScore < 10) {
    if (r->year > 0 && !r->retriedNoYear) {
      r->retriedNoYear = 1;
      char eq[384], url[768];
      url_enc(r->clean, eq, sizeof eq);
      snprintf(url, sizeof url, TMDB_BASE "/search/movie?api_key=%s&query=%s", tmdb_api_key(), eq);
      net_get_timeout(url, 8000, on_movie_search, r);
      return;
    }
    /* Fallback to Stremio Cinemeta */
    char eq[384], url[768];
    url_enc(r->clean, eq, sizeof eq);
    snprintf(url, sizeof url, "https://v3-cinemeta.strem.io/catalog/movie/top/search=%s.json", eq);
    net_get_timeout(url, 8000, on_cinemeta_search, r);
    return;
  }

  char url[512];
  snprintf(url, sizeof url, TMDB_BASE "/movie/%d?api_key=%s&append_to_response=credits",
           bestId, tmdb_api_key());
  net_get_timeout(url, 8000, on_movie_detail, r);
}

void tmdb_fetch_movie(const char *title, int year, const char *lang,
                      void (*cb)(const TmdbMovieDetails *det, void *ud), void *ud) {
  if (!title || !*title) { if (cb) cb(NULL, ud); return; }
  MovieReq *r = calloc(1, sizeof *r);
  char clean[256], noYear[256];
  xtream_clean_title(title, clean, sizeof clean);
  int titleYear = extract_trailing_year(clean, noYear, sizeof noYear);
  norm_title(title, r->clean, sizeof r->clean);
  r->year = (year > 0) ? year : titleYear;
  if (lang) snprintf(r->lang, sizeof r->lang, "%s", lang);
  r->cb = cb; r->ud = ud;

  char eq[384], url[768];
  url_enc(r->clean, eq, sizeof eq);
  if (r->year > 0) {
    snprintf(url, sizeof url, TMDB_BASE "/search/movie?api_key=%s&query=%s&primary_release_year=%d",
             tmdb_api_key(), eq, r->year);
  } else {
    snprintf(url, sizeof url, TMDB_BASE "/search/movie?api_key=%s&query=%s",
             tmdb_api_key(), eq);
  }
  net_get_timeout(url, 8000, on_movie_search, r);
}

/* ---- Actor Search & Credits ---- */
typedef struct {
  void (*cb)(const TmdbActor *actors, int n, void *ud);
  void *ud;
} ActorReq;

static void on_actor_search(int st, const unsigned char *body, size_t len, void *ud) {
  (void)len;
  ActorReq *r = ud;
  if (st < 200 || st >= 300 || !body) {
    if (r->cb) r->cb(NULL, 0, r->ud);
    free(r);
    return;
  }
  cJSON *j = net_json(body);
  const cJSON *res = j ? js_arr(j, "results") : NULL;
  TmdbActor list[8];
  int n = 0;
  const cJSON *a;
  cJSON_ArrayForEach(a, res) {
    if (n >= 8) break;
    TmdbActor *ta = &list[n++];
    memset(ta, 0, sizeof *ta);
    ta->id = js_int(a, "id", 0);
    snprintf(ta->name, sizeof ta->name, "%s", js_str(a, "name", ""));
    ta->popularity = (float)js_num(a, "popularity", 0);
    const char *pp = js_str(a, "profile_path", "");
    if (*pp) snprintf(ta->profileUrl, sizeof ta->profileUrl, TMDB_IMG "/w185%s", pp);
    const cJSON *kf = js_arr(a, "known_for"), *k;
    int kc = 0;
    cJSON_ArrayForEach(k, kf) {
      if (kc >= 3) break;
      const char *kt = js_str(k, "title", js_str(k, "name", ""));
      if (*kt) {
        if (ta->knownFor[0]) strncat(ta->knownFor, ", ", sizeof ta->knownFor - strlen(ta->knownFor) - 1);
        strncat(ta->knownFor, kt, sizeof ta->knownFor - strlen(ta->knownFor) - 1);
        kc++;
      }
    }
  }
  net_json_free(j);
  if (r->cb) r->cb(list, n, r->ud);
  free(r);
}

void tmdb_search_actor(const char *query,
                       void (*cb)(const TmdbActor *actors, int n, void *ud), void *ud) {
  if (!query || strlen(query) < 2) { if (cb) cb(NULL, 0, ud); return; }
  ActorReq *r = calloc(1, sizeof *r);
  r->cb = cb; r->ud = ud;
  char eq[256], url[640];
  url_enc(query, eq, sizeof eq);
  snprintf(url, sizeof url, TMDB_BASE "/search/person?api_key=%s&query=%s&include_adult=false",
           tmdb_api_key(), eq);
  net_get_timeout(url, 8000, on_actor_search, r);
}

typedef struct {
  void (*cb)(const cJSON *credits, void *ud);
  void *ud;
} CreditsReq;

static void on_credits(int st, const unsigned char *body, size_t len, void *ud) {
  (void)len;
  CreditsReq *r = ud;
  cJSON *j = (st >= 200 && st < 300 && body) ? net_json(body) : NULL;
  if (r->cb) r->cb(j, r->ud);
  net_json_free(j);
  free(r);
}

void tmdb_actor_credits(int personId,
                        void (*cb)(const cJSON *credits, void *ud), void *ud) {
  if (personId <= 0) { if (cb) cb(NULL, ud); return; }
  CreditsReq *r = calloc(1, sizeof *r);
  r->cb = cb; r->ud = ud;
  char url[512];
  snprintf(url, sizeof url, TMDB_BASE "/person/%d/combined_credits?api_key=%s", personId, tmdb_api_key());
  net_get_timeout(url, 8000, on_credits, r);
}
