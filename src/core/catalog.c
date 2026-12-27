#include "core/catalog.h"
#include "core/net.h"
#include "core/stremio.h"
#include "core/tmdb.h"
#include "cJSON.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#define TMDB_IMG_W500 "https://image.tmdb.org/t/p/w500"

int catalog_is_item(const OtvItem *it) {
  if (!it) return 0;
  return (strncmp(it->tvgId, "tmdb:", 5) == 0 || strncmp(it->tvgId, "stremio:", 8) == 0);
}

void catalog_item_id(const OtvItem *it, char *typeOut, size_t tCap, char *idOut, size_t iCap) {
  typeOut[0] = 0;
  idOut[0] = 0;
  if (!it) return;
  if (strncmp(it->tvgId, "stremio:", 8) == 0) {
    const char *p = it->tvgId + 8;
    const char *col = strchr(p, ':');
    if (col) {
      size_t tl = (size_t)(col - p);
      if (tl >= tCap) tl = tCap - 1;
      memcpy(typeOut, p, tl);
      typeOut[tl] = 0;
    } else {
      snprintf(typeOut, tCap, "%s", p);
    }
    snprintf(idOut, iCap, "%s", it->baseId);
  } else if (strncmp(it->tvgId, "tmdb:", 5) == 0) {
    snprintf(typeOut, tCap, "%s", it->tvgId + 5);
    snprintf(idOut, iCap, "%s", it->baseId);
  }
}

static void list_append(OtvItemList *list, const OtvItem *it) {
  if (list->count >= list->cap) {
    int nc = list->cap > 0 ? list->cap * 2 : 32;
    OtvItem *ni = realloc(list->items, (size_t)nc * sizeof(OtvItem));
    if (!ni) return;
    list->items = ni;
    list->cap = nc;
  }
  list->items[list->count++] = *it;
}

typedef struct {
  int           isStremio;
  char          stremioType[24];
  char          addonName[64];
  char          baseUrl[384];
  char          query[192];
  char          defaultType[24];
  char          today[16];
  int           requireDate;
  CatalogListCb cb;
  void         *ud;
} CatCtx;

static void on_tmdb_list(int st, const unsigned char *body, size_t len, void *ud) {
  (void)len;
  CatCtx *ctx = ud;
  OtvItemList out = {0};
  if (st < 200 || st >= 300 || !body) {
    if (ctx->cb) ctx->cb(0, "Failed to load TMDB catalog", NULL, ctx->ud);
    free(ctx);
    return;
  }
  cJSON *j = net_json(body);
  const cJSON *res = j ? cJSON_GetObjectItem(j, "results") : NULL;
  if (cJSON_IsArray(res)) {
    const cJSON *el;
    cJSON_ArrayForEach(el, res) {
      const cJSON *id = cJSON_GetObjectItem(el, "id");
      const cJSON *ti = cJSON_GetObjectItem(el, "title");
      const cJSON *nm = cJSON_GetObjectItem(el, "name");
      const char *title = cJSON_IsString(ti) ? ti->valuestring : (cJSON_IsString(nm) ? nm->valuestring : "");
      if (!cJSON_IsNumber(id) || !*title) continue;

      const cJSON *adult = cJSON_GetObjectItem(el, "adult");
      if (cJSON_IsTrue(adult)) continue;
      const cJSON *pp = cJSON_GetObjectItem(el, "poster_path");
      if (!cJSON_IsString(pp) || pp->valuestring[0] != '/') continue; /* skip unreleased/posterless stubs */
      const cJSON *mt = cJSON_GetObjectItem(el, "media_type");
      const char *type = cJSON_IsString(mt) ? mt->valuestring : ctx->defaultType;
      int isSer = (strcasecmp(type, "tv") == 0 || strcasecmp(type, "series") == 0);
      const cJSON *rd = cJSON_GetObjectItem(el, isSer ? "first_air_date" : "release_date");
      if (ctx->requireDate && (!cJSON_IsString(rd) || strlen(rd->valuestring) < 4)) continue; /* skip undated stubs on date-sorted sections */
      if (ctx->today[0] && cJSON_IsString(rd) && strlen(rd->valuestring) >= 10 &&
          strncmp(rd->valuestring, ctx->today, 10) > 0) continue; /* skip future/unreleased dates */

      OtvItem it;
      memset(&it, 0, sizeof it);
      snprintf(it.title, sizeof it.title, "%s", title);
      snprintf(it.rawTitle, sizeof it.rawTitle, "%s", title);
      snprintf(it.category, sizeof it.category, "%s", ctx->addonName);
      snprintf(it.tvgId, sizeof it.tvgId, "tmdb:%s", isSer ? "series" : "movie");
      snprintf(it.baseId, sizeof it.baseId, "%d", (int)id->valuedouble);
      it.isVod = 1;
      it.isSeries = isSer;
      if (isSer) it.seriesId = (long)id->valuedouble;
      else it.streamId = (long)id->valuedouble;

      snprintf(it.logo, sizeof it.logo, TMDB_IMG_W500 "%s", pp->valuestring);
      if (cJSON_IsString(rd) && strlen(rd->valuestring) >= 4) {
        snprintf(it.releaseDate, sizeof it.releaseDate, "%.4s", rd->valuestring);
      }
      const cJSON *ov = cJSON_GetObjectItem(el, "overview");
      if (cJSON_IsString(ov)) snprintf(it.plot, sizeof it.plot, "%s", ov->valuestring);
      const cJSON *va = cJSON_GetObjectItem(el, "vote_average");
      if (cJSON_IsNumber(va) && va->valuedouble > 0.0) {
        snprintf(it.rating, sizeof it.rating, "%.1f", va->valuedouble);
      }
      list_append(&out, &it);
    }
  }
  if (j) net_json_free(j);
  if (ctx->cb) ctx->cb(1, NULL, &out, ctx->ud);
  else otv_itemlist_free(&out);
  free(ctx);
}

static void on_stremio_catalog(int st, const unsigned char *body, size_t len, void *ud) {
  (void)len;
  CatCtx *ctx = ud;
  OtvItemList out = {0};
  if (st < 200 || st >= 300 || !body) {
    if (ctx->cb) ctx->cb(0, "Failed to load addon catalog", NULL, ctx->ud);
    free(ctx);
    return;
  }
  cJSON *j = net_json(body);
  const cJSON *metas = j ? cJSON_GetObjectItem(j, "metas") : NULL;
  if (cJSON_IsArray(metas)) {
    const cJSON *el;
    cJSON_ArrayForEach(el, metas) {
      const cJSON *id = cJSON_GetObjectItem(el, "id");
      const cJSON *nm = cJSON_GetObjectItem(el, "name");
      const cJSON *ty = cJSON_GetObjectItem(el, "type");
      if (!cJSON_IsString(id) || !*id->valuestring || !cJSON_IsString(nm) || !*nm->valuestring) continue;
      const char *type = (cJSON_IsString(ty) && *ty->valuestring) ? ty->valuestring : ctx->stremioType;
      int isLive = (strcasecmp(type, "tv") == 0 || strcasecmp(type, "channel") == 0);
      int isSer = (strcasecmp(type, "series") == 0);

      OtvItem it;
      memset(&it, 0, sizeof it);
      snprintf(it.title, sizeof it.title, "%s", nm->valuestring);
      snprintf(it.rawTitle, sizeof it.rawTitle, "%s", nm->valuestring);
      snprintf(it.category, sizeof it.category, "%s", ctx->addonName);
      snprintf(it.tvgId, sizeof it.tvgId, "stremio:%s:%s", type, ctx->addonName);
      snprintf(it.baseId, sizeof it.baseId, "%s", id->valuestring);
      it.isVod = !isLive;
      it.isSeries = isSer;

      const cJSON *ps = cJSON_GetObjectItem(el, "poster");
      if (cJSON_IsString(ps)) snprintf(it.logo, sizeof it.logo, "%s", ps->valuestring);
      const cJSON *ds = cJSON_GetObjectItem(el, "description");
      if (cJSON_IsString(ds)) snprintf(it.plot, sizeof it.plot, "%s", ds->valuestring);
      const cJSON *yr = cJSON_GetObjectItem(el, "releaseInfo");
      if (cJSON_IsString(yr)) snprintf(it.releaseDate, sizeof it.releaseDate, "%.4s", yr->valuestring);
      const cJSON *ir = cJSON_GetObjectItem(el, "imdbRating");
      if (cJSON_IsString(ir)) snprintf(it.rating, sizeof it.rating, "%s", ir->valuestring);

      list_append(&out, &it);
    }
  }
  if (j) net_json_free(j);
  if (ctx->cb) ctx->cb(1, NULL, &out, ctx->ud);
  else otv_itemlist_free(&out);
  free(ctx);
}

void catalog_fetch(const char *section, int skip, const char *searchQuery, CatalogListCb cb, void *ud) {
  if (!section || !*section) {
    if (cb) cb(0, "Unknown catalog", NULL, ud);
    return;
  }

  /* Synced Stremio addon catalog: "stremio:<index>" */
  if (strncmp(section, "stremio:", 8) == 0) {
    int idx = atoi(section + 8);
    const StremioCatalog *sc = stremio_catalog_get(idx);
    if (!sc) {
      if (cb) cb(0, "SYNCING", NULL, ud);
      return;
    }
    if (skip > 0 && !sc->hasSkip && !(searchQuery && *searchQuery)) {
      OtvItemList empty = {0};
      if (cb) cb(1, NULL, &empty, ud);
      return;
    }
    char path[384];
    if (searchQuery && *searchQuery && sc->hasSearch) {
      snprintf(path, sizeof path, "/catalog/%s/%s/search=%s.json", sc->type, sc->id, searchQuery);
    } else if (skip > 0 && sc->hasSkip) {
      snprintf(path, sizeof path, "/catalog/%s/%s/skip=%d.json", sc->type, sc->id, skip);
    } else {
      snprintf(path, sizeof path, "/catalog/%s/%s.json", sc->type, sc->id);
    }
    char url[768];
    stremio_build_url(sc->baseUrl, sc->query, path, url, sizeof url);
    CatCtx *ctx = calloc(1, sizeof *ctx);
    ctx->isStremio = 1;
    snprintf(ctx->stremioType, sizeof ctx->stremioType, "%s", sc->type);
    snprintf(ctx->addonName, sizeof ctx->addonName, "%s", sc->addonName);
    snprintf(ctx->baseUrl, sizeof ctx->baseUrl, "%s", sc->baseUrl);
    snprintf(ctx->query, sizeof ctx->query, "%s", sc->query);
    ctx->cb = cb; ctx->ud = ud;
    net_get_timeout(url, 15000, on_stremio_catalog, ctx);
    return;
  }

  /* TMDB Core & Malayalam Cinema rows */
  const char *key = tmdb_api_key();
  if (!key || !*key) {
    if (cb) cb(0, "TMDB API key not configured", NULL, ud);
    return;
  }

  time_t now = time(NULL);
  struct tm tmv;
  localtime_r(&now, &tmv);
  char today[16];
  snprintf(today, sizeof today, "%04d-%02d-%02d", tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday);
  int yAgo = tmv.tm_year + 1899;
  int mAgo = tmv.tm_mon + 1;
  int dAgo = tmv.tm_mday;
  if (mAgo == 2 && dAgo == 29) dAgo = 28;
  char yearAgo[16];
  snprintf(yearAgo, sizeof yearAgo, "%04d-%02d-%02d", yAgo, mAgo, dAgo);

  int page = (skip / 20) + 1;
  char url[640];
  CatCtx *ctx = calloc(1, sizeof *ctx);
  snprintf(ctx->today, sizeof ctx->today, "%s", today);
  ctx->cb = cb; ctx->ud = ud;

  if (strcmp(section, "ml_new") == 0) {
    ctx->requireDate = 1;
    snprintf(ctx->defaultType, sizeof ctx->defaultType, "movie");
    snprintf(ctx->addonName, sizeof ctx->addonName, "New Malayalam (OTT)");
    snprintf(url, sizeof url,
             "https://api.themoviedb.org/3/discover/movie?api_key=%s&with_original_language=ml"
             "&with_runtime.gte=60&include_video=false&include_adult=false"
             "&sort_by=primary_release_date.desc&primary_release_date.gte=%s"
             "&primary_release_date.lte=%s&with_release_type=4%%7C3&page=%d",
             key, yearAgo, today, page);
  } else if (strcmp(section, "ml_2026") == 0 || strcmp(section, "ml_2025") == 0) {
    const char *yr = (section[6] == '6') ? "2026" : "2025";
    ctx->requireDate = 1;
    snprintf(ctx->defaultType, sizeof ctx->defaultType, "movie");
    snprintf(ctx->addonName, sizeof ctx->addonName, "Malayalam %s", yr);
    snprintf(url, sizeof url,
             "https://api.themoviedb.org/3/discover/movie?api_key=%s&with_original_language=ml"
             "&primary_release_year=%s&with_runtime.gte=60&include_video=false&include_adult=false"
             "&sort_by=primary_release_date.desc&primary_release_date.lte=%s&page=%d",
             key, yr, today, page);
  } else if (strcmp(section, "ml_prime") == 0 || strcmp(section, "ml_netflix") == 0 ||
             strcmp(section, "ml_hotstar") == 0 || strcmp(section, "ml_manorama") == 0 ||
             strcmp(section, "ml_sonyliv") == 0 || strcmp(section, "ml_zee5") == 0 ||
             strcmp(section, "ml_sunnxt") == 0) {
    const char *pid = !strcmp(section, "ml_prime") ? "119"
                    : !strcmp(section, "ml_netflix") ? "8"
                    : !strcmp(section, "ml_hotstar") ? "122"
                    : !strcmp(section, "ml_manorama") ? "482"
                    : !strcmp(section, "ml_sonyliv") ? "237"
                    : !strcmp(section, "ml_zee5") ? "232" : "309";
    const char *pname = !strcmp(section, "ml_prime") ? "Prime Video"
                      : !strcmp(section, "ml_netflix") ? "Netflix"
                      : !strcmp(section, "ml_hotstar") ? "JioHotstar"
                      : !strcmp(section, "ml_manorama") ? "ManoramaMAX"
                      : !strcmp(section, "ml_sonyliv") ? "SonyLIV"
                      : !strcmp(section, "ml_zee5") ? "ZEE5" : "Sun NXT";
    ctx->requireDate = 1;
    snprintf(ctx->defaultType, sizeof ctx->defaultType, "movie");
    snprintf(ctx->addonName, sizeof ctx->addonName, "Malayalam · %s", pname);
    snprintf(url, sizeof url,
             "https://api.themoviedb.org/3/discover/movie?api_key=%s&with_original_language=ml"
             "&watch_region=IN&with_watch_providers=%s&with_watch_monetization_types=flatrate%%7Cfree%%7Cads"
             "&with_runtime.gte=60&include_video=false&include_adult=false"
             "&sort_by=primary_release_date.desc&primary_release_date.lte=%s&page=%d",
             key, pid, today, page);
  } else if (strcmp(section, "ml_pop") == 0) {
    snprintf(ctx->defaultType, sizeof ctx->defaultType, "movie");
    snprintf(ctx->addonName, sizeof ctx->addonName, "Popular Malayalam");
    snprintf(url, sizeof url,
             "https://api.themoviedb.org/3/discover/movie?api_key=%s&with_original_language=ml"
             "&with_runtime.gte=60&include_video=false&include_adult=false"
             "&sort_by=popularity.desc&vote_count.gte=5&page=%d",
             key, page);
  } else if (strcmp(section, "ml_top") == 0) {
    snprintf(ctx->defaultType, sizeof ctx->defaultType, "movie");
    snprintf(ctx->addonName, sizeof ctx->addonName, "Top Rated Malayalam");
    snprintf(url, sizeof url,
             "https://api.themoviedb.org/3/discover/movie?api_key=%s&with_original_language=ml"
             "&with_runtime.gte=60&include_video=false&include_adult=false"
             "&sort_by=vote_average.desc&vote_count.gte=25&page=%d",
             key, page);
  } else if (strcmp(section, "pop_movies") == 0) {
    snprintf(ctx->defaultType, sizeof ctx->defaultType, "movie");
    snprintf(ctx->addonName, sizeof ctx->addonName, "Popular Movies");
    snprintf(url, sizeof url, "https://api.themoviedb.org/3/movie/popular?api_key=%s&page=%d", key, page);
  } else if (strcmp(section, "top_movies") == 0) {
    snprintf(ctx->defaultType, sizeof ctx->defaultType, "movie");
    snprintf(ctx->addonName, sizeof ctx->addonName, "Top Rated Movies");
    snprintf(url, sizeof url, "https://api.themoviedb.org/3/movie/top_rated?api_key=%s&page=%d", key, page);
  } else if (strcmp(section, "pop_series") == 0) {
    snprintf(ctx->defaultType, sizeof ctx->defaultType, "tv");
    snprintf(ctx->addonName, sizeof ctx->addonName, "Popular TV Series");
    snprintf(url, sizeof url, "https://api.themoviedb.org/3/tv/popular?api_key=%s&page=%d", key, page);
  } else {
    snprintf(ctx->defaultType, sizeof ctx->defaultType, "movie");
    snprintf(ctx->addonName, sizeof ctx->addonName, "Trending Now");
    snprintf(url, sizeof url, "https://api.themoviedb.org/3/trending/all/week?api_key=%s&page=%d", key, page);
  }
  net_get_timeout(url, 12000, on_tmdb_list, ctx);
}

typedef struct {
  void (*cb)(int ok, const char *title, const char *plot, const char *poster, const char *bg, void *ud);
  void *ud;
} MetaCtx;

static void on_meta_resp(int st, const unsigned char *body, size_t len, void *ud) {
  (void)len;
  MetaCtx *mc = ud;
  if (st >= 200 && st < 300 && body) {
    cJSON *j = net_json(body);
    const cJSON *m = j ? cJSON_GetObjectItem(j, "meta") : NULL;
    if (cJSON_IsObject(m)) {
      const cJSON *nm = cJSON_GetObjectItem(m, "name");
      const cJSON *ds = cJSON_GetObjectItem(m, "description");
      const cJSON *ps = cJSON_GetObjectItem(m, "poster");
      const cJSON *bg = cJSON_GetObjectItem(m, "background");
      if (mc->cb) mc->cb(1,
                         cJSON_IsString(nm) ? nm->valuestring : "",
                         cJSON_IsString(ds) ? ds->valuestring : "",
                         cJSON_IsString(ps) ? ps->valuestring : "",
                         cJSON_IsString(bg) ? bg->valuestring : "",
                         mc->ud);
      if (j) net_json_free(j);
      free(mc);
      return;
    }
    if (j) net_json_free(j);
  }
  if (mc->cb) mc->cb(0, "", "", "", "", mc->ud);
  free(mc);
}

void catalog_fetch_meta(const char *baseUrl, const char *query, const char *type, const char *id,
                        void (*cb)(int ok, const char *title, const char *plot, const char *poster, const char *bg, void *ud),
                        void *ud) {
  if (!baseUrl || !*baseUrl || !type || !*type || !id || !*id) {
    if (cb) cb(0, "", "", "", "", ud);
    return;
  }
  char path[256], url[768];
  snprintf(path, sizeof path, "/meta/%s/%s.json", type, id);
  stremio_build_url(baseUrl, query, path, url, sizeof url);
  MetaCtx *mc = calloc(1, sizeof *mc);
  mc->cb = cb; mc->ud = ud;
  net_get_timeout(url, 12000, on_meta_resp, mc);
}
