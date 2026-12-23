#include "core/streams.h"
#include "core/net.h"
#include "core/stremio.h"
#include "core/tmdb.h"
#include "cJSON.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static unsigned g_streamGen = 0;

static int has_ci(const char *hay, const char *needle) {
  if (!hay || !needle || !*needle) return 0;
  size_t nl = strlen(needle);
  for (const char *p = hay; *p; p++) {
    if (strncasecmp(p, needle, nl) == 0) return 1;
  }
  return 0;
}

static void parse_size_label(const char *txt, char *out, size_t cap) {
  out[0] = 0;
  if (!txt) return;
  for (const char *p = txt; *p; p++) {
    if (!isdigit((unsigned char)*p)) continue;
    char num[16];
    int k = 0;
    while ((isdigit((unsigned char)p[k]) || p[k] == '.') && k < 12) { num[k] = p[k]; k++; }
    num[k] = 0;
    const char *u = p + k;
    while (*u == ' ') u++;
    if (strncasecmp(u, "GB", 2) == 0 || strncasecmp(u, "GiB", 3) == 0) {
      snprintf(out, cap, "%s GB", num);
      return;
    }
    if (strncasecmp(u, "MB", 2) == 0 || strncasecmp(u, "MiB", 3) == 0) {
      snprintf(out, cap, "%s MB", num);
      return;
    }
  }
}

static void classify_stream(StreamCandidate *sc, const char *metaText, const char *url) {
  sc->score = 0;
  /* Resolution */
  if (has_ci(metaText, "2160p") || has_ci(metaText, "4k") || has_ci(metaText, "uhd")) {
    snprintf(sc->resBadge, sizeof sc->resBadge, "4K");
    sc->score += 400;
  } else if (has_ci(metaText, "1080p") || has_ci(metaText, "fhd")) {
    snprintf(sc->resBadge, sizeof sc->resBadge, "1080p");
    sc->score += 300;
  } else if (has_ci(metaText, "720p")) {
    snprintf(sc->resBadge, sizeof sc->resBadge, "720p");
    sc->score += 200;
  } else if (has_ci(metaText, "480p") || has_ci(metaText, "sd")) {
    snprintf(sc->resBadge, sizeof sc->resBadge, "SD");
    sc->score += 100;
  }
  /* HDR / DV */
  if (has_ci(metaText, "dolby vision") || has_ci(metaText, "dovi") || has_ci(metaText, " dv ") || has_ci(metaText, ".dv.")) {
    snprintf(sc->hdrBadge, sizeof sc->hdrBadge, "DV");
    sc->score += 60;
  } else if (has_ci(metaText, "hdr10+")) {
    snprintf(sc->hdrBadge, sizeof sc->hdrBadge, "HDR10+");
    sc->score += 50;
  } else if (has_ci(metaText, "hdr")) {
    snprintf(sc->hdrBadge, sizeof sc->hdrBadge, "HDR");
    sc->score += 40;
  }
  /* Codec */
  if (has_ci(metaText, "hevc") || has_ci(metaText, "x265") || has_ci(metaText, "h265") || has_ci(metaText, "h.265")) {
    snprintf(sc->codecBadge, sizeof sc->codecBadge, "HEVC");
    sc->score += 15;
  } else if (has_ci(metaText, "av1")) {
    snprintf(sc->codecBadge, sizeof sc->codecBadge, "AV1");
    sc->score += 10;
  } else if (has_ci(metaText, "x264") || has_ci(metaText, "h264") || has_ci(metaText, "h.264")) {
    snprintf(sc->codecBadge, sizeof sc->codecBadge, "H264");
    sc->score += 8;
  }
  /* Audio */
  if (has_ci(metaText, "atmos")) { snprintf(sc->audioBadge, sizeof sc->audioBadge, "ATMOS"); sc->score += 20; }
  else if (has_ci(metaText, "truehd")) { snprintf(sc->audioBadge, sizeof sc->audioBadge, "TRUEHD"); sc->score += 18; }
  else if (has_ci(metaText, "dts")) { snprintf(sc->audioBadge, sizeof sc->audioBadge, "DTS"); sc->score += 12; }
  else if (has_ci(metaText, "eac3") || has_ci(metaText, "ddp") || has_ci(metaText, "dd+")) { snprintf(sc->audioBadge, sizeof sc->audioBadge, "DD+"); sc->score += 10; }
  else if (has_ci(metaText, "ac3") || has_ci(metaText, "dd5.1")) { snprintf(sc->audioBadge, sizeof sc->audioBadge, "AC3"); sc->score += 8; }
  else if (has_ci(metaText, "aac")) { snprintf(sc->audioBadge, sizeof sc->audioBadge, "AAC"); sc->score += 4; }

  parse_size_label(metaText, sc->sizeLabel, sizeof sc->sizeLabel);

  if (has_ci(url, ".m3u8") || has_ci(url, ".ts")) sc->isLive = 1;
  if (has_ci(metaText, "[rd+]") || has_ci(metaText, "[tb+]") || has_ci(metaText, "[ad+]") ||
      has_ci(metaText, "⚡") || has_ci(metaText, "cached")) {
    sc->score += 120;
  }
}

static int cmp_stream_desc(const void *a, const void *b) {
  const StreamCandidate *sa = (const StreamCandidate *)a;
  const StreamCandidate *sb = (const StreamCandidate *)b;
  if (sb->score != sa->score) return sb->score - sa->score;
  return strcmp(sa->addonName, sb->addonName);
}

typedef struct {
  unsigned        gen;
  int             pending;
  int             isLiveType;
  StreamCandidate list[STREAMS_MAX];
  int             count;
  StreamsDoneCb   cb;
  void           *ud;
} StreamsCtx;

typedef struct {
  StreamsCtx *shared;
  char        addonName[48];
} ReqCtx;

static void on_addon_streams(int st, const unsigned char *body, size_t len, void *ud) {
  (void)len;
  ReqCtx *rq = ud;
  StreamsCtx *ctx = rq->shared;
  char aname[48];
  snprintf(aname, sizeof aname, "%s", rq->addonName);
  free(rq);

  if (ctx->gen != g_streamGen) {
    ctx->pending--;
    if (ctx->pending <= 0) free(ctx);
    return;
  }

  if (st >= 200 && st < 300 && body) {
    cJSON *j = net_json(body);
    const cJSON *arr = j ? cJSON_GetObjectItem(j, "streams") : NULL;
    if (cJSON_IsArray(arr)) {
      const cJSON *el;
      cJSON_ArrayForEach(el, arr) {
        if (ctx->count >= STREAMS_MAX) break;
        const cJSON *u = cJSON_GetObjectItem(el, "url");
        /* Strict constraint: direct HTTPS URLs only (no P2P/infoHash/magnet). */
        if (!cJSON_IsString(u) || strncasecmp(u->valuestring, "https://", 8) != 0) continue;

        /* Deduplicate identical URLs */
        int dup = 0;
        for (int i = 0; i < ctx->count; i++) {
          if (strcmp(ctx->list[i].url, u->valuestring) == 0) { dup = 1; break; }
        }
        if (dup) continue;

        StreamCandidate *sc = &ctx->list[ctx->count++];
        memset(sc, 0, sizeof *sc);
        snprintf(sc->url, sizeof sc->url, "%s", u->valuestring);
        snprintf(sc->addonName, sizeof sc->addonName, "%s", aname);

        const cJSON *nm = cJSON_GetObjectItem(el, "name");
        const cJSON *tl = cJSON_GetObjectItem(el, "title");
        const cJSON *ds = cJSON_GetObjectItem(el, "description");
        const char *ns = cJSON_IsString(nm) ? nm->valuestring : "";
        const char *ts = cJSON_IsString(tl) ? tl->valuestring : (cJSON_IsString(ds) ? ds->valuestring : "");

        char combined[512];
        snprintf(combined, sizeof combined, "%s %s", ns, ts);
        for (char *p = combined; *p; p++) if (*p == '\n' || *p == '\r') *p = ' ';
        snprintf(sc->title, sizeof sc->title, "%s", combined[0] ? combined : aname);
        classify_stream(sc, combined, sc->url);
        if (ctx->isLiveType) sc->isLive = 1;
      }
    }
    if (j) net_json_free(j);
  }

  ctx->pending--;
  if (ctx->count > 1) qsort(ctx->list, (size_t)ctx->count, sizeof(StreamCandidate), cmp_stream_desc);
  if (ctx->cb) ctx->cb(ctx->list, ctx->count, ctx->pending, ctx->ud);
  if (ctx->pending <= 0) free(ctx);
}

void streams_cancel(void) { g_streamGen++; }

void streams_fetch(const char *type, const char *id, int season, int episode,
                   StreamsDoneCb cb, void *ud) {
  g_streamGen++;
  if (!type || !*type || !id || !*id) {
    if (cb) cb(NULL, 0, 0, ud);
    return;
  }

  StreamsCtx *ctx = calloc(1, sizeof *ctx);
  ctx->gen = g_streamGen;
  ctx->isLiveType = (strcasecmp(type, "tv") == 0 || strcasecmp(type, "channel") == 0);
  ctx->cb = cb;
  ctx->ud = ud;

  int nAdd = stremio_addon_count();
  char path[256];
  if (strcasecmp(type, "series") == 0 && season > 0 && episode > 0) {
    snprintf(path, sizeof path, "/stream/series/%s:%d:%d.json", id, season, episode);
  } else {
    snprintf(path, sizeof path, "/stream/%s/%s.json", type, id);
  }

  for (int i = 0; i < nAdd; i++) {
    const StremioAddon *a = stremio_addon_get(i);
    if (!stremio_addon_matches(a, type, id)) continue;
    char url[768];
    stremio_build_url(a->baseUrl, a->query, path, url, sizeof url);
    if (!url[0]) continue;
    ReqCtx *rq = calloc(1, sizeof *rq);
    rq->shared = ctx;
    snprintf(rq->addonName, sizeof rq->addonName, "%s", a->name[0] ? a->name : a->id);
    ctx->pending++;
    net_get_timeout(url, 15000, on_addon_streams, rq);
  }

  if (ctx->pending == 0) {
    if (cb) cb(NULL, 0, 0, ud);
    free(ctx);
  }
}

typedef struct {
  unsigned      gen;
  int           isSeries;
  int           season;
  int           episode;
  StreamsDoneCb cb;
  void         *ud;
} TmdbResCtx;

static void on_tmdb_ext_ids(int st, const unsigned char *body, size_t len, void *ud) {
  (void)len;
  TmdbResCtx *rc = ud;
  if (rc->gen != g_streamGen) { free(rc); return; }
  char imdb[32] = "";
  if (st >= 200 && st < 300 && body) {
    cJSON *j = net_json(body);
    if (j) {
      const cJSON *im = cJSON_GetObjectItem(j, "imdb_id");
      if (cJSON_IsString(im) && *im->valuestring) snprintf(imdb, sizeof imdb, "%s", im->valuestring);
      else {
        const cJSON *ext = cJSON_GetObjectItem(j, "external_ids");
        const cJSON *eim = ext ? cJSON_GetObjectItem(ext, "imdb_id") : NULL;
        if (cJSON_IsString(eim) && *eim->valuestring) snprintf(imdb, sizeof imdb, "%s", eim->valuestring);
      }
      net_json_free(j);
    }
  }
  if (imdb[0]) {
    streams_fetch(rc->isSeries ? "series" : "movie", imdb, rc->season, rc->episode, rc->cb, rc->ud);
  } else if (rc->cb) {
    rc->cb(NULL, 0, 0, rc->ud);
  }
  free(rc);
}

static void fetch_tmdb_imdb(int tmdbId, int isSeries, int season, int episode, StreamsDoneCb cb, void *ud) {
  const char *key = tmdb_api_key();
  if (!key || !*key || tmdbId <= 0) {
    if (cb) cb(NULL, 0, 0, ud);
    return;
  }
  g_streamGen++;
  TmdbResCtx *rc = calloc(1, sizeof *rc);
  rc->gen = g_streamGen;
  rc->isSeries = isSeries;
  rc->season = season;
  rc->episode = episode;
  rc->cb = cb;
  rc->ud = ud;

  char url[512];
  snprintf(url, sizeof url,
           "https://api.themoviedb.org/3/%s/%d?api_key=%s&append_to_response=external_ids",
           isSeries ? "tv" : "movie", tmdbId, key);
  net_get_timeout(url, 10000, on_tmdb_ext_ids, rc);
}

void streams_fetch_tmdb_movie(int tmdbId, StreamsDoneCb cb, void *ud) {
  fetch_tmdb_imdb(tmdbId, 0, 0, 0, cb, ud);
}
void streams_fetch_tmdb_series(int tmdbId, int season, int episode, StreamsDoneCb cb, void *ud) {
  fetch_tmdb_imdb(tmdbId, 1, season, episode, cb, ud);
}
