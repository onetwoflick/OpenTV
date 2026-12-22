#include "core/xtream.h"
#include "core/net.h"
#include "core/store.h"
#include "core/json.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

/* ---- Config Persistence ---- */
void xtream_load_config(OtvConfig *out) {
  if (!out) return;
  memset(out, 0, sizeof *out);
  snprintf(out->serverUrl, sizeof out->serverUrl, "%s", store_get("xtream_url", ""));
  snprintf(out->username, sizeof out->username, "%s", store_get("xtream_user", ""));
  snprintf(out->password, sizeof out->password, "%s", store_get("xtream_pass", ""));
  snprintf(out->status, sizeof out->status, "%s", store_get("xtream_status", ""));
  snprintf(out->expiry, sizeof out->expiry, "%s", store_get("xtream_expiry", ""));
  out->activeCons = atoi(store_get("xtream_cons", "0"));
  out->maxCons = atoi(store_get("xtream_maxcons", "1"));
  out->configured = (out->serverUrl[0] && out->username[0] && out->password[0]) ? 1 : 0;
}

void xtream_save_config(const OtvConfig *cfg) {
  if (!cfg) return;
  store_set("xtream_url", cfg->serverUrl);
  store_set("xtream_user", cfg->username);
  store_set("xtream_pass", cfg->password);
  if (cfg->status[0]) store_set("xtream_status", cfg->status);
  if (cfg->expiry[0]) store_set("xtream_expiry", cfg->expiry);
  char b[32];
  snprintf(b, sizeof b, "%d", cfg->activeCons); store_set("xtream_cons", b);
  snprintf(b, sizeof b, "%d", cfg->maxCons); store_set("xtream_maxcons", b);
}

void xtream_clear_config(void) {
  store_remove("xtream_url");
  store_remove("xtream_user");
  store_remove("xtream_pass");
  store_remove("xtream_status");
  store_remove("xtream_expiry");
  store_remove("xtream_cons");
  store_remove("xtream_maxcons");
}

/* ---- String Helpers ---- */
static void normalize_url(const char *in, char *out, size_t cap) {
  if (!in || !*in) { out[0] = 0; return; }
  while (*in == ' ' || *in == '\t') in++;
  if (strncasecmp(in, "http://", 7) != 0 && strncasecmp(in, "https://", 8) != 0) {
    snprintf(out, cap, "http://%s", in);
  } else {
    snprintf(out, cap, "%s", in);
  }
  size_t len = strlen(out);
  while (len > 0 && (out[len - 1] == '/' || out[len - 1] == ' ')) {
    out[--len] = 0;
  }
}

static void url_encode(const char *in, char *out, size_t cap) {
  static const char HEX[] = "0123456789ABCDEF";
  size_t o = 0;
  for (const unsigned char *p = (const unsigned char *)in; *p && o + 4 < cap; p++) {
    if (isalnum(*p) || *p == '-' || *p == '_' || *p == '.' || *p == '~') {
      out[o++] = (char)*p;
    } else {
      out[o++] = '%';
      out[o++] = HEX[(*p >> 4) & 15];
      out[o++] = HEX[*p & 15];
    }
  }
  out[o] = 0;
}

static void upper_str(const char *in, char *out, size_t cap) {
  size_t i = 0;
  for (; in && in[i] && i + 1 < cap; i++) out[i] = (char)toupper((unsigned char)in[i]);
  out[i] = 0;
}

static void trim_inplace(char *s) {
  if (!s) return;
  char *p = s;
  while (*p && (unsigned char)*p <= ' ') p++;
  if (p != s) memmove(s, p, strlen(p) + 1);
  size_t n = strlen(s);
  while (n > 0 && (unsigned char)s[n - 1] <= ' ') s[--n] = 0;
}

/* ---- Dummy Header & Gold TV Filtering ---- */
int xtream_is_dummy_header(const char *name) {
  if (!name || !*name) return 0;
  char t[256];
  snprintf(t, sizeof t, "%s", name);
  trim_inplace(t);
  if (strstr(t, "#####") || strstr(t, "#*#*#") || strstr(t, "=====")) return 1;
  if (!strncmp(t, "---", 3) || !strncmp(t, "***", 3) || !strncmp(t, "###", 3)) return 1;
  size_t n = strlen(t);
  if (n >= 2 && t[0] == '#' && t[n - 1] == '#') return 1;
  if (n >= 3 && (t[0] == '-' || t[0] == '=' || t[0] == '*' || t[0] == '_') &&
      t[1] == t[0] && t[2] == t[0]) return 1;
  return 0;
}

int xtream_is_gold_tv(const char *name) {
  if (!name) return 0;
  char u[256];
  upper_str(name, u, sizeof u);
  const char *g = strstr(u, "GOLD");
  if (!g) return 0;
  const char *tv = strstr(g, "TV");
  if (!tv) return 0;
  return strstr(tv, "24/7") != NULL || strstr(tv, "24X7") != NULL;
}

/* ---- Title Cleaner ---- */
void xtream_clean_title(const char *raw, char *out, size_t cap) {
  if (!raw || !*raw) { if (cap) out[0] = 0; return; }
  char s[512];
  snprintf(s, sizeof s, "%s", raw);
  trim_inplace(s);

  static const char *const PREFIXES[] = {
    "VOD", "AS", "LIVE", "MOVIES", "MOVIE", "SERIES", "4K", "FHD", "HD", "SD", "HEVC",
    "SOUTH INDIA", "SOUTH IND", "IND", "IN", "SIN", "US", "UK", "EN", "ML", "MAL",
    "TAM", "TEL", "KAN", "HIN", "MALAYALAM", "ENGLISH", "HINDI", "TAMIL", "TELUGU", "KANNADA",
    "LATEST MOVIES", "LATEST", "MOVIES 4K", "NETFLIX MOVIES", "NETFLIX", "DISNEY+", "DISNEY",
    "HBO", "AMAZON PRIME", "AMAZON", "APPLE TV+", "APPLE", "VIP", "PREMIUM", NULL
  };

  for (int pass = 0; pass < 8; pass++) {
    char prev[512];
    snprintf(prev, sizeof prev, "%s", s);
    trim_inplace(s);

    /* Strip leading [...] or (...) */
    if (s[0] == '[') {
      char *e = strchr(s, ']');
      if (e) { memmove(s, e + 1, strlen(e + 1) + 1); trim_inplace(s); }
    } else if (s[0] == '(') {
      char *e = strchr(s, ')');
      if (e) { memmove(s, e + 1, strlen(e + 1) + 1); trim_inplace(s); }
    }

    /* Strip trailing [...] or (...) */
    size_t len = strlen(s);
    if (len > 2 && s[len - 1] == ']') {
      char *o = strrchr(s, '[');
      if (o && o > s) { *o = 0; trim_inplace(s); }
    } else if (len > 2 && s[len - 1] == ')') {
      char *o = strrchr(s, '(');
      if (o && o > s) { *o = 0; trim_inplace(s); }
    }

    /* Strip provider prefix + delimiter */
    for (int i = 0; PREFIXES[i]; i++) {
      size_t pl = strlen(PREFIXES[i]);
      if (strncasecmp(s, PREFIXES[i], pl) == 0) {
        char *after = s + pl;
        while (*after == ' ') after++;
        if (*after == ':' || *after == '|' || *after == '-' || *after == '/' ||
            !strncmp(after, "\xe2\x80\x93", 3) || !strncmp(after, "\xe2\x80\x94", 3)) {
          if (!strncmp(after, "\xe2\x80\x93", 3) || !strncmp(after, "\xe2\x80\x94", 3)) after += 3;
          else after += 1;
          memmove(s, after, strlen(after) + 1);
          trim_inplace(s);
          break;
        }
      }
    }

    /* Strip leading/trailing orphaned delimiters */
    if (s[0] == '|' || s[0] == ':' || s[0] == '/' || s[0] == '\\' || s[0] == '-') {
      memmove(s, s + 1, strlen(s));
      trim_inplace(s);
    }
    len = strlen(s);
    if (len > 0 && (s[len - 1] == '-' || s[len - 1] == ':')) {
      s[--len] = 0;
      trim_inplace(s);
    }

    if (strcmp(s, prev) == 0) break;
  }

  /* Strip file extensions */
  size_t len = strlen(s);
  const char *exts[] = { ".mp4", ".mkv", ".avi", ".webm", ".ts" };
  for (int i = 0; i < 5; i++) {
    size_t el = strlen(exts[i]);
    if (len > el && strcasecmp(s + len - el, exts[i]) == 0) {
      s[len - el] = 0;
      trim_inplace(s);
      break;
    }
  }

  snprintf(out, cap, "%s", s);
}

static int is_foreign_vod_cat(const char *name) {
  static const char *const FOR[] = {
    "FR -", "FR |", "IT -", "IT |", "DE -", "DE |", "ES -", "ES |",
    "PT -", "PT |", "NL -", "NL |", "PL -", "PL |", "RO -", "RO |",
    "TR -", "TR |", "RU -", "RU |", "AR -", "AR |",
    "[FR]", "[IT]", "[DE]", "[ES]", "[PT]", "[NL]", "[PL]", "[TR]",
    "FRENCH", "ITALIAN", "GERMAN", "SPANISH", "PORTUGUESE", "ARABIC",
    "TURKISH", "POLISH", "DUTCH", "RUSSIAN", "ADULT", "XXX",
    "MULTI", "MULTI-LANG", "MULTILANG", "LATIN", "BRAZIL",
    "SWEDISH", "NORWEGIAN", "DANISH", "FINNISH", "GREEK", "ALBANIAN", "BALKAN", "EX-YU", NULL
  };
  for (int i = 0; FOR[i]; i++) {
    if (strstr(name, FOR[i])) return 1;
  }
  return 0;
}

/* ---- Category Matching ---- */
static int match_category(const char *catName, const char *section, int isVod) {
  if (!catName || !*catName) return 0;
  char name[256];
  upper_str(catName, name, sizeof name);
  trim_inplace(name);

  if (!strcmp(section, "malayalam") || !strcmp(section, "vod-malayalam")) {
    if (isVod) {
      return !strcmp(name, "VOD | IN | MALAYALAM") || strstr(name, "MALAYALAM") != NULL;
    }
    return !strcmp(name, "AS | IN | MALAYALAM") || strstr(name, "MALAYALAM") != NULL;
  }

  if (isVod) {
    if (!strcmp(section, "vod-south-indian")) return strstr(name, "SOUTH INDIAN") != NULL;
    if (is_foreign_vod_cat(name)) return 0;
    if (!strcmp(section, "vod-latest")) return strstr(name, "LATEST MOVIES") != NULL || (strstr(name, "LATEST") && strstr(name, "MOVIES"));
    if (!strcmp(section, "vod-4k")) return (strstr(name, "MOVIES 4K") || (strstr(name, "4K") && strstr(name, "MOVIES"))) && !strstr(name, "NETFLIX");
    if (!strcmp(section, "vod-netflix-4k")) return strstr(name, "NETFLIX") && strstr(name, "4K");
    if (!strcmp(section, "vod-netflix")) return strstr(name, "NETFLIX") && !strstr(name, "4K") && (strstr(name, "EN") || strstr(name, "VOD"));
    if (!strcmp(section, "vod-disney")) return strstr(name, "DISNEY") != NULL;
    if (!strcmp(section, "vod-hbo-prime")) return strstr(name, "HBO") || strstr(name, "AMAZON") || strstr(name, "PRIME");
    if (!strcmp(section, "vod-sports")) return !strcmp(name, "VOD | SPORTS") || (strstr(name, "SPORTS") && strstr(name, "VOD"));
    if (!strcmp(section, "vod-apple")) return strstr(name, "APPLE") && (strstr(name, "TV") || strstr(name, "+"));
    if (!strcmp(section, "vod-paramount")) return strstr(name, "PARAMOUNT") != NULL;
    return 0;
  }

  /* Live TV */
  if (!strcmp(section, "live-nba")) return !strcmp(name, "AM | USA | NBA") || !strcmp(name, "AM | USA | NBA IN ARENA") || strstr(name, "NBA") != NULL;
  if (!strcmp(section, "live-sports")) {
    return !strcmp(name, "AM | USA | SPORTS") || !strcmp(name, "AM | USA | ESPN PLUS") ||
           !strcmp(name, "AM | USA | NBA") || !strcmp(name, "AM | USA | NBA IN ARENA") ||
           !strcmp(name, "AM | USA | NFL") || !strcmp(name, "AM | USA | UFC & MMA") ||
           !strcmp(name, "AM | USA | NCAA") || !strcmp(name, "AM | USA | WNBA") ||
           !strcmp(name, "AM | USA | FLO SPORTS TV");
  }
  if (!strcmp(section, "live-news")) return !strcmp(name, "AM | USA | NEWS") || (strstr(name, "NEWS") && strstr(name, "USA"));
  if (!strcmp(section, "live-ent")) return !strcmp(name, "AM | USA | ENTERTAINMENT") || !strcmp(name, "AM | USA | PREMIUM");
  if (!strcmp(section, "live-local")) {
    if (strncmp(name, "AM | USA", 8) != 0) return 0;
    return strstr(name, "ABC") || strstr(name, "CBS") || strstr(name, "NBC") ||
           strstr(name, "FOX") || strstr(name, "PBS") || strstr(name, "CW & MY");
  }
  if (!strcmp(section, "english")) {
    if (strncmp(name, "AM | USA", 8) != 0 && !strstr(name, "US |")) return 0;
    static const char *const BLOAT[] = { "ABC", "CBS", "NBC", "FOX", "PBS", "CW & MY", "MLB", "MILB", "CINEMANIA", "24/7", NULL };
    for (int i = 0; BLOAT[i]; i++) if (strstr(name, BLOAT[i])) return 0;
    static const char *const KEEP[] = { "NEWS", "SPORTS", "NBA", "ESPN PLUS", "PREMIUM", "ENTERTAINMENT", "WNBA", "FLO SPORTS", NULL };
    for (int i = 0; KEEP[i]; i++) if (strstr(name, KEEP[i])) return 1;
  }
  return 0;
}

/* ---- Item List Helpers ---- */
static void list_push(OtvItemList *l, const OtvItem *it) {
  if (l->count >= l->cap) {
    int ncap = l->cap ? l->cap * 2 : 64;
    OtvItem *n = realloc(l->items, (size_t)ncap * sizeof(OtvItem));
    if (!n) return;
    l->items = n;
    l->cap = ncap;
  }
  l->items[l->count++] = *it;
}

void otv_itemlist_free(OtvItemList *list) {
  if (!list) return;
  free(list->items);
  list->items = NULL;
  list->count = list->cap = 0;
}

void otv_series_info_free(OtvSeriesInfo *info) {
  if (!info) return;
  for (int i = 0; i < info->nseasons; i++) free(info->seasons[i].eps);
  free(info->seasons);
  info->seasons = NULL;
  info->nseasons = 0;
}

/* ---- Authenticate ---- */
typedef struct {
  OtvConfig cfg;
  XtreamAuthCb cb;
  void *ud;
} AuthReq;

static void on_auth(int st, const unsigned char *body, size_t len, void *ud) {
  (void)len;
  AuthReq *r = ud;
  if (st < 200 || st >= 300 || !body) {
    if (r->cb) r->cb(0, "Could not connect to IPTV server", NULL, r->ud);
    free(r);
    return;
  }
  cJSON *j = net_json(body);
  const cJSON *ui = j ? cJSON_GetObjectItemCaseSensitive(j, "user_info") : NULL;
  if (!ui || !js_int(ui, "auth", 0)) {
    net_json_free(j);
    if (r->cb) r->cb(0, "Invalid username or password", NULL, r->ud);
    free(r);
    return;
  }
  snprintf(r->cfg.status, sizeof r->cfg.status, "%s", js_str(ui, "status", "Active"));
  const char *exp = js_str(ui, "exp_date", "");
  if (exp && *exp) {
    time_t et = (time_t)atoll(exp);
    struct tm *tm = localtime(&et);
    if (tm) strftime(r->cfg.expiry, sizeof r->cfg.expiry, "%Y-%m-%d", tm);
  }
  if (!r->cfg.expiry[0]) snprintf(r->cfg.expiry, sizeof r->cfg.expiry, "Unlimited");
  r->cfg.activeCons = atoi(js_str(ui, "active_cons", "0"));
  r->cfg.maxCons = atoi(js_str(ui, "max_connections", "1"));
  r->cfg.configured = 1;
  net_json_free(j);
  if (r->cb) r->cb(1, NULL, &r->cfg, r->ud);
  free(r);
}

void xtream_authenticate(const OtvConfig *cfg, XtreamAuthCb cb, void *ud) {
  if (!cfg || !cfg->serverUrl[0]) {
    if (cb) cb(0, "Missing server URL", NULL, ud);
    return;
  }
  AuthReq *r = calloc(1, sizeof *r);
  r->cfg = *cfg;
  normalize_url(cfg->serverUrl, r->cfg.serverUrl, sizeof r->cfg.serverUrl);

  char eu[256], ep[256], api[1024];
  url_encode(r->cfg.username, eu, sizeof eu);
  url_encode(r->cfg.password, ep, sizeof ep);
  snprintf(api, sizeof api, "%s/player_api.php?username=%s&password=%s", r->cfg.serverUrl, eu, ep);
  r->cb = cb; r->ud = ud;
  net_get_timeout(api, 12000, on_auth, r);
}

/* ---- Generic Category + Stream Fetcher ---- */
typedef struct {
  char id[32];
  char name[128];
} CatEntry;

typedef struct {
  OtvConfig cfg;
  char section[64];
  int kind; /* 0 = live, 1 = vod, 2 = series */
  XtreamListCb cb;
  void *ud;
  CatEntry cats[64];
  int ncats;
  int pending;
  OtvItemList out;
} FetchCtx;

static int cmp_vod_newest(const void *a, const void *b) {
  const OtvItem *x = a, *y = b;
  if (y->addedTs != x->addedTs) return (y->addedTs > x->addedTs) ? 1 : -1;
  if (y->streamId != x->streamId) return (y->streamId > x->streamId) ? 1 : -1;
  return 0;
}

static int cmp_series_newest(const void *a, const void *b) {
  const OtvItem *x = a, *y = b;
  if (y->seriesId != x->seriesId) return (y->seriesId > x->seriesId) ? 1 : -1;
  return 0;
}

static const char *find_cat_name_exact(const FetchCtx *ctx, const char *catId) {
  if (!catId || !*catId) return NULL;
  for (int i = 0; i < ctx->ncats; i++) {
    if (!strcmp(ctx->cats[i].id, catId)) return ctx->cats[i].name;
  }
  return NULL;
}

static const char *find_cat_name(const FetchCtx *ctx, const char *catId) {
  const char *exact = find_cat_name_exact(ctx, catId);
  if (exact) return exact;
  return ctx->ncats > 0 ? ctx->cats[0].name : "General";
}

/* In-place cycle permutation so sorting thousands of ~6.7 KB OtvItem structs only allocates 4 B/item. */
static const OtvItem *g_sortItems = NULL;
static int cmp_idx_vod_newest(const void *a, const void *b) {
  return cmp_vod_newest(&g_sortItems[*(const int *)a], &g_sortItems[*(const int *)b]);
}
static int cmp_idx_series_newest(const void *a, const void *b) {
  return cmp_series_newest(&g_sortItems[*(const int *)a], &g_sortItems[*(const int *)b]);
}
static void sort_items_fast(OtvItem *items, int n, int isSeries) {
  if (!items || n <= 1) return;
  int *order = malloc((size_t)n * sizeof(int));
  unsigned char *done = calloc((size_t)n, 1);
  if (!order || !done) {
    free(order); free(done);
    qsort(items, (size_t)n, sizeof(OtvItem), isSeries ? cmp_series_newest : cmp_vod_newest);
    return;
  }
  for (int i = 0; i < n; i++) order[i] = i;
  g_sortItems = items;
  qsort(order, (size_t)n, sizeof(int), isSeries ? cmp_idx_series_newest : cmp_idx_vod_newest);
  g_sortItems = NULL;
  OtvItem tmp;
  for (int i = 0; i < n; i++) {
    if (done[i] || order[i] == i) { done[i] = 1; continue; }
    int cur = i;
    tmp = items[i];
    for (;;) {
      int next = order[cur];
      done[cur] = 1;
      if (next == i) { items[cur] = tmp; break; }
      items[cur] = items[next];
      cur = next;
    }
  }
  free(order);
  free(done);
}

static void parse_streams_array(FetchCtx *ctx, const cJSON *arr) {
  char malSubcat[96] = "General";
  const cJSON *st;
  cJSON_ArrayForEach(st, arr) {
    const char *raw = js_str(st, "name", "");
    if (!*raw) continue;

    if (ctx->kind == 0) {
      if (xtream_is_dummy_header(raw)) {
        if (!strcmp(ctx->section, "malayalam")) {
          char tmp[128];
          snprintf(tmp, sizeof tmp, "%s", raw);
          for (char *p = tmp; *p; p++) if (*p == '#') *p = ' ';
          trim_inplace(tmp);
          char *dash = strstr(tmp, "-");
          if (dash) {
            dash++;
            trim_inplace(dash);
            if (*dash) snprintf(malSubcat, sizeof malSubcat, "%s", dash);
          } else if (*tmp) {
            snprintf(malSubcat, sizeof malSubcat, "%s", tmp);
          }
        }
        continue;
      }
      if (xtream_is_gold_tv(raw)) continue;
    }

    const char *catId = js_str(st, "category_id", "");
    const char *catName = NULL;
    if (ctx->kind == 2 && !strcmp(ctx->section, "all")) {
      catName = find_cat_name_exact(ctx, catId);
      if (!catName) continue; /* skip excluded/foreign categories BEFORE zeroing OtvItem */
    } else {
      catName = find_cat_name(ctx, catId);
    }

    OtvItem it;
    memset(&it, 0, sizeof it);
    snprintf(it.rawTitle, sizeof it.rawTitle, "%s", raw);
    xtream_clean_title(raw, it.title, sizeof it.title);
    if (!it.title[0]) snprintf(it.title, sizeof it.title, "%s", raw);
    if (ctx->kind == 0 && !strcmp(ctx->section, "malayalam")) {
      snprintf(it.category, sizeof it.category, "Malayalam %s", malSubcat);
    } else {
      snprintf(it.category, sizeof it.category, "%s", catName);
    }

    it.isXtream = 1;

    if (ctx->kind == 0) {
      it.streamId = (long)js_num(st, "stream_id", 0);
      snprintf(it.logo, sizeof it.logo, "%s", js_str(st, "stream_icon", ""));
      snprintf(it.streams[0].url, sizeof it.streams[0].url, "%s/live/%s/%s/%ld.m3u8",
               ctx->cfg.serverUrl, ctx->cfg.username, ctx->cfg.password, it.streamId);
      snprintf(it.streams[0].quality, sizeof it.streams[0].quality, "Auto (HLS)");
      snprintf(it.streams[1].url, sizeof it.streams[1].url, "%s/live/%s/%s/%ld.ts",
               ctx->cfg.serverUrl, ctx->cfg.username, ctx->cfg.password, it.streamId);
      snprintf(it.streams[1].quality, sizeof it.streams[1].quality, "MPEG-TS");
      it.nstreams = 2;
      snprintf(it.streamUrl, sizeof it.streamUrl, "%s", it.streams[0].url);
    } else if (ctx->kind == 1) {
      it.isVod = 1;
      it.streamId = (long)js_num(st, "stream_id", 0);
      snprintf(it.logo, sizeof it.logo, "%s", js_str(st, "stream_icon", ""));
      snprintf(it.rating, sizeof it.rating, "%s", js_str(st, "rating", ""));
      const char *ext = js_str(st, "container_extension", "mp4");
      if (!*ext) ext = "mp4";
      snprintf(it.ext, sizeof it.ext, "%s", ext);
      const char *added = js_str(st, "added", "");
      long long ts = atoll(added);
      it.addedTs = (ts > 1000000LL) ? ts : it.streamId;

      snprintf(it.streams[0].url, sizeof it.streams[0].url, "%s/movie/%s/%s/%ld.%s",
               ctx->cfg.serverUrl, ctx->cfg.username, ctx->cfg.password, it.streamId, ext);
      snprintf(it.streams[0].quality, sizeof it.streams[0].quality, "%s Video", ext);
      it.nstreams = 1;
      if (strcasecmp(ext, "mp4") != 0) {
        snprintf(it.streams[1].url, sizeof it.streams[1].url, "%s/movie/%s/%s/%ld.mp4",
                 ctx->cfg.serverUrl, ctx->cfg.username, ctx->cfg.password, it.streamId);
        snprintf(it.streams[1].quality, sizeof it.streams[1].quality, "MP4 Stream");
        it.nstreams = 2;
      }
      snprintf(it.streamUrl, sizeof it.streamUrl, "%s", it.streams[0].url);
    } else {
      it.isVod = 1;
      it.isSeries = 1;
      it.seriesId = (long)js_num(st, "series_id", 0);
      snprintf(it.logo, sizeof it.logo, "%s", js_str(st, "cover", ""));
      snprintf(it.rating, sizeof it.rating, "%s", js_str(st, "rating", ""));
      snprintf(it.plot, sizeof it.plot, "%s", js_str(st, "plot", ""));
      snprintf(it.releaseDate, sizeof it.releaseDate, "%s", js_str(st, "releaseDate", ""));
    }

    list_push(&ctx->out, &it);
  }
}

static void on_streams_part(int st, const unsigned char *body, size_t len, void *ud) {
  (void)len;
  FetchCtx *ctx = ud;
  if (st >= 200 && st < 300 && body) {
    cJSON *arr = net_json(body);
    if (cJSON_IsArray(arr)) parse_streams_array(ctx, arr);
    net_json_free(arr);
  }
  ctx->pending--;
  int isAllSeries = (ctx->kind == 2 && !strcmp(ctx->section, "all"));
  int doneCount = ctx->ncats - ctx->pending;
  int deliverWave = isAllSeries && ctx->out.count > 0 && (doneCount == 1 || (doneCount % 4) == 0) && ctx->pending > 0;
  if (deliverWave && ctx->cb) {
    OtvItemList wave = ctx->out;
    memset(&ctx->out, 0, sizeof ctx->out);
    if (wave.count > 1) sort_items_fast(wave.items, wave.count, 1);
    ctx->cb(1, NULL, &wave, ctx->ud);
    return;
  }
  if (ctx->pending <= 0) {
    if ((ctx->kind == 1 || ctx->kind == 2) && ctx->out.count > 1) {
      sort_items_fast(ctx->out.items, ctx->out.count, ctx->kind == 2);
    }
    if (ctx->cb) ctx->cb(1, NULL, &ctx->out, ctx->ud);
    else otv_itemlist_free(&ctx->out);
    free(ctx);
  }
}

static void on_categories(int st, const unsigned char *body, size_t len, void *ud) {
  (void)len;
  FetchCtx *ctx = ud;
  if (st < 200 || st >= 300 || !body) {
    if (ctx->cb) ctx->cb(0, "Failed to load categories", NULL, ctx->ud);
    free(ctx);
    return;
  }

  cJSON *cats = net_json(body);
  const cJSON *c;
  cJSON_ArrayForEach(c, cats) {
    if (ctx->ncats >= 64) break;
    const char *cn = js_str(c, "category_name", "");
    const char *cid = js_str(c, "category_id", "");
    if (!*cn || !*cid) continue;

    int match = 0;
    if (ctx->kind == 2) {
      char u[256]; upper_str(cn, u, sizeof u);
      if (!strcmp(ctx->section, "indian")) match = strstr(u, "INDIAN") != NULL;
      else if (is_foreign_vod_cat(u)) match = 0;
      else if (!strcmp(ctx->section, "netflix")) match = strstr(u, "NETFLIX") != NULL;
      else if (!strcmp(ctx->section, "latest")) match = strstr(u, "NEW RELEASES") || strstr(u, "LATEST") || strstr(u, "TV SHOWS");
      else if (!strcmp(ctx->section, "doc")) match = strstr(u, "DOCUMENTARY") != NULL;
      else match = 1;
    } else {
      match = match_category(cn, ctx->section, ctx->kind == 1);
    }

    if (match) {
      snprintf(ctx->cats[ctx->ncats].id, sizeof ctx->cats[0].id, "%s", cid);
      snprintf(ctx->cats[ctx->ncats].name, sizeof ctx->cats[0].name, "%s", cn);
      ctx->ncats++;
    }
  }
  net_json_free(cats);

  if (ctx->ncats == 0) {
    if (ctx->cb) ctx->cb(1, NULL, &ctx->out, ctx->ud);
    free(ctx);
    return;
  }

  char eu[256], ep[256];
  url_encode(ctx->cfg.username, eu, sizeof eu);
  url_encode(ctx->cfg.password, ep, sizeof ep);
  const char *act = (ctx->kind == 0) ? "get_live_streams" : (ctx->kind == 1) ? "get_vod_streams" : "get_series";

  /* All Series loads ALL allowed categories progressively: first wave appears immediately, rest append in background. */

  ctx->pending = ctx->ncats;
  for (int i = 0; i < ctx->ncats; i++) {
    char ec[64], url[1024];
    url_encode(ctx->cats[i].id, ec, sizeof ec);
    snprintf(url, sizeof url, "%s/player_api.php?username=%s&password=%s&action=%s&category_id=%s",
             ctx->cfg.serverUrl, eu, ep, act, ec);
    net_get_timeout(url, 12000, on_streams_part, ctx);
  }
}

static void start_fetch(int kind, const char *section, XtreamListCb cb, void *ud) {
  OtvConfig cfg;
  xtream_load_config(&cfg);
  if (!cfg.configured) {
    if (cb) cb(0, "IPTV account not configured", NULL, ud);
    return;
  }

  FetchCtx *ctx = calloc(1, sizeof *ctx);
  ctx->cfg = cfg;
  normalize_url(cfg.serverUrl, ctx->cfg.serverUrl, sizeof ctx->cfg.serverUrl);
  snprintf(ctx->section, sizeof ctx->section, "%s", section ? section : "malayalam");
  ctx->kind = kind;
  ctx->cb = cb;
  ctx->ud = ud;

  char eu[256], ep[256], url[1024];
  url_encode(ctx->cfg.username, eu, sizeof eu);
  url_encode(ctx->cfg.password, ep, sizeof ep);
  const char *act = (kind == 0) ? "get_live_categories" : (kind == 1) ? "get_vod_categories" : "get_series_categories";
  snprintf(url, sizeof url, "%s/player_api.php?username=%s&password=%s&action=%s",
           ctx->cfg.serverUrl, eu, ep, act);
  net_get_timeout(url, 12000, on_categories, ctx);
}

void xtream_fetch_live(const char *section, XtreamListCb cb, void *ud) {
  start_fetch(0, section, cb, ud);
}

void xtream_fetch_vod(const char *section, XtreamListCb cb, void *ud) {
  start_fetch(1, section, cb, ud);
}

void xtream_fetch_series(const char *section, XtreamListCb cb, void *ud) {
  start_fetch(2, section, cb, ud);
}

/* ---- Series Info (Seasons & Episodes) ---- */
typedef struct {
  OtvConfig cfg;
  XtreamSeriesInfoCb cb;
  void *ud;
} SeriesInfoReq;

static int cmp_ep_num(const void *a, const void *b) {
  const OtvEpisode *x = a, *y = b;
  return x->epNum - y->epNum;
}

static int cmp_season_num(const void *a, const void *b) {
  const OtvSeason *x = a, *y = b;
  return x->seasonNum - y->seasonNum;
}

static void on_series_info(int st, const unsigned char *body, size_t len, void *ud) {
  (void)len;
  SeriesInfoReq *r = ud;
  if (st < 200 || st >= 300 || !body) {
    if (r->cb) r->cb(0, "Could not fetch series episodes", NULL, r->ud);
    free(r);
    return;
  }

  cJSON *j = net_json(body);
  const cJSON *epsMap = j ? cJSON_GetObjectItemCaseSensitive(j, "episodes") : NULL;
  if (!cJSON_IsObject(epsMap)) {
    net_json_free(j);
    if (r->cb) r->cb(0, "No episodes available", NULL, r->ud);
    free(r);
    return;
  }

  OtvSeriesInfo info;
  memset(&info, 0, sizeof info);
  const cJSON *inf = cJSON_GetObjectItemCaseSensitive(j, "info");
  if (inf) {
    snprintf(info.title, sizeof info.title, "%s", js_str(inf, "name", ""));
    snprintf(info.plot, sizeof info.plot, "%s", js_str(inf, "plot", ""));
    const cJSON *bd = cJSON_GetObjectItemCaseSensitive(inf, "backdrop_path");
    if (cJSON_IsArray(bd) && cJSON_GetArraySize(bd) > 0) {
      const char *u = cJSON_GetStringValue(cJSON_GetArrayItem(bd, 0));
      if (u) snprintf(info.backdrop, sizeof info.backdrop, "%s", u);
    }
  }

  int ns = cJSON_GetArraySize(epsMap);
  if (ns > 0) {
    info.seasons = calloc((size_t)ns, sizeof(OtvSeason));
    const cJSON *arr = NULL;
    cJSON_ArrayForEach(arr, epsMap) {
      if (!cJSON_IsArray(arr)) continue;
      int sNum = arr->string ? atoi(arr->string) : 1;
      int nEp = cJSON_GetArraySize(arr);
      if (nEp <= 0) continue;
      OtvSeason *s = &info.seasons[info.nseasons++];
      s->seasonNum = sNum;
      s->eps = calloc((size_t)nEp, sizeof(OtvEpisode));
      const cJSON *ep;
      cJSON_ArrayForEach(ep, arr) {
        OtvEpisode *e = &s->eps[s->count++];
        e->season = sNum;
        e->epNum = js_int(ep, "episode_num", s->count);
        snprintf(e->id, sizeof e->id, "%s", js_str(ep, "id", ""));
        if (!e->id[0]) {
          long long idNum = (long long)js_num(ep, "id", 0);
          if (idNum > 0) snprintf(e->id, sizeof e->id, "%lld", idNum);
        }
        xtream_clean_title(js_str(ep, "title", ""), e->title, sizeof e->title);
        if (!e->title[0]) snprintf(e->title, sizeof e->title, "Episode %d", e->epNum);
        const char *ext = js_str(ep, "container_extension", "mp4");
        if (!*ext) ext = "mp4";
        snprintf(e->ext, sizeof e->ext, "%s", ext);
        const cJSON *ei = cJSON_GetObjectItemCaseSensitive(ep, "info");
        if (ei) {
          snprintf(e->duration, sizeof e->duration, "%s", js_str(ei, "duration", ""));
          snprintf(e->thumb, sizeof e->thumb, "%s", js_str(ei, "movie_image", ""));
        }
        snprintf(e->streamUrl, sizeof e->streamUrl, "%s/series/%s/%s/%s.%s",
                 r->cfg.serverUrl, r->cfg.username, r->cfg.password, e->id, e->ext);
      }
      qsort(s->eps, (size_t)s->count, sizeof(OtvEpisode), cmp_ep_num);
    }
    qsort(info.seasons, (size_t)info.nseasons, sizeof(OtvSeason), cmp_season_num);
  }

  net_json_free(j);
  if (r->cb) r->cb(1, NULL, &info, r->ud);
  else otv_series_info_free(&info);
  free(r);
}

void xtream_fetch_series_info(long seriesId, XtreamSeriesInfoCb cb, void *ud) {
  OtvConfig cfg;
  xtream_load_config(&cfg);
  if (!cfg.configured) {
    if (cb) cb(0, "IPTV account not configured", NULL, ud);
    return;
  }
  SeriesInfoReq *r = calloc(1, sizeof *r);
  r->cfg = cfg;
  normalize_url(cfg.serverUrl, r->cfg.serverUrl, sizeof r->cfg.serverUrl);
  r->cb = cb; r->ud = ud;

  char eu[256], ep[256], api[1024];
  url_encode(r->cfg.username, eu, sizeof eu);
  url_encode(r->cfg.password, ep, sizeof ep);
  snprintf(api, sizeof api, "%s/player_api.php?username=%s&password=%s&action=get_series_info&series_id=%ld",
           r->cfg.serverUrl, eu, ep, seriesId);
  net_get_timeout(api, 12000, on_series_info, r);
}

/* ---- Normalized Match Title (strips prefixes, years, quality/lang tags, punctuation) ---- */
static void strip_trailing_year_tag(char *s) {
  for (int pass = 0; pass < 4; pass++) {
    trim_inplace(s);
    size_t n = strlen(s);
    if (n <= 4) break;
    /* (...) or [...] at end */
    if (s[n - 1] == ')' || s[n - 1] == ']') {
      char open = (s[n - 1] == ')') ? '(' : '[';
      char *p = strrchr(s, open);
      if (p && p > s) { *p = 0; trim_inplace(s); continue; }
    }
    /* "- 2024" or " 2024" at end (only if something non-empty remains before it) */
    if (n >= 6 && (s[n - 5] == ' ' || s[n - 5] == '-' || s[n - 5] == '_') &&
        isdigit((unsigned char)s[n - 4]) && isdigit((unsigned char)s[n - 3]) &&
        isdigit((unsigned char)s[n - 2]) && isdigit((unsigned char)s[n - 1])) {
      int yr = atoi(s + n - 4);
      if (yr >= 1920 && yr <= 2035) {
        size_t cut = n - 4;
        while (cut > 0 && (s[cut - 1] == ' ' || s[cut - 1] == '-' || s[cut - 1] == '_')) cut--;
        if (cut > 0) { s[cut] = 0; trim_inplace(s); continue; }
      }
    }
    /* Trailing quality / language tokens */
    static const char *const SUFFIXES[] = {
      "DUAL AUDIO", "MULTI AUDIO", "MALAYALAM", "ENGLISH", "TAMIL", "TELUGU",
      "KANNADA", "HINDI", "DUBBED", "UNCUT", "4K", "UHD", "FHD", "HD",
      "HEVC", "HDR10", "HDR", "10BIT", "DV", "ATMOS", "ESUB", "SUB", NULL
    };
    int matched = 0;
    for (int i = 0; SUFFIXES[i]; i++) {
      size_t sl = strlen(SUFFIXES[i]);
      if (n > sl + 1 && strcasecmp(s + n - sl, SUFFIXES[i]) == 0 &&
          (s[n - sl - 1] == ' ' || s[n - sl - 1] == '-' || s[n - sl - 1] == '|' || s[n - sl - 1] == '.')) {
        size_t cut = n - sl;
        while (cut > 0 && (s[cut - 1] == ' ' || s[cut - 1] == '-' || s[cut - 1] == '|' || s[cut - 1] == '.')) cut--;
        if (cut > 0) { s[cut] = 0; trim_inplace(s); matched = 1; break; }
      }
    }
    if (!matched) break;
  }
}

void xtream_norm_match_title(const char *raw, char *out, size_t cap) {
  if (!out || cap == 0) return;
  out[0] = 0;
  if (!raw || !*raw) return;
  char clean[512];
  xtream_clean_title(raw, clean, sizeof clean);
  if (!clean[0]) snprintf(clean, sizeof clean, "%s", raw);
  strip_trailing_year_tag(clean);
  size_t j = 0;
  for (size_t i = 0; clean[i] && j + 1 < cap; i++) {
    unsigned char c = (unsigned char)clean[i];
    if (isalnum(c)) out[j++] = (char)tolower(c);
  }
  out[j] = 0;
}

/* ---- Per-Tab Search Index (Live TV / Movies / TV Series) ---- */
typedef struct {
  char id[32];
  char name[64];
  unsigned char keep;
} TabCatInfo;

typedef struct {
  OtvConfig cfg;
  int kind; /* 0=live, 1=vod, 2=series */
  TabCatInfo *cats;
  int ncats;
  XtreamSearchIndexCb cb;
  void *ud;
} TabSearchCtx;

static int is_wanted_search_cat(const char *catName, int kind) {
  if (!catName || !*catName) return 1;
  char u[256];
  upper_str(catName, u, sizeof u);
  trim_inplace(u);
  (void)kind;
  /* Never filter out Indian / Malayalam / English / Sports / Major Streaming categories */
  if (strstr(u, "MALAYALAM") || strstr(u, "SOUTH IND") || strstr(u, "| IN |") || strstr(u, "INDIA") ||
      strstr(u, "HINDI") || strstr(u, "TAMIL") || strstr(u, "TELUGU") || strstr(u, "KANNADA") ||
      strstr(u, "ENGLISH") || strstr(u, "USA") || strstr(u, "UK") || strstr(u, "NBA") ||
      strstr(u, "SPORTS") || strstr(u, "NETFLIX") || strstr(u, "DISNEY") ||
      strstr(u, "PRIME") || strstr(u, "HBO") || strstr(u, "APPLE") || strstr(u, "PARAMOUNT")) {
    return !strstr(u, "ADULT") && !strstr(u, "XXX") && !is_foreign_vod_cat(u);
  }
  if (is_foreign_vod_cat(u)) return 0;
  static const char *const EXTRA_FOR[] = {
    "EU |", "EU -", "AF |", "AF -", "LA |", "LA -", "EX-YU", "EXYU", "BALKAN",
    "SE |", "SE -", "NO |", "NO -", "DK |", "DK -", "FI |", "FI -",
    "GR |", "GR -", "HU |", "HU -", "CZ |", "CZ -", "BG |", "BG -",
    "AL |", "AL -", "PK |", "PK -", "BD |", "BD -", "BR |", "BR -",
    "MX |", "MX -", "IR |", "IR -", "IL |", "IL -", "KR |", "JP |",
    "SWEDISH", "NORWEGIAN", "DANISH", "FINNISH", "GREEK", "ALBANIAN",
    "HUNGARIAN", "CZECH", "BULGARIAN", "UKRAINIAN", "PERSIAN", "FARSI",
    "KURDISH", "HEBREW", "VIETNAM", "THAI", "PHILIPPINES", "FILIPINO",
    "INDONESIA", "MALAYSIA", "BRAZIL", "LATIN", NULL
  };
  for (int i = 0; EXTRA_FOR[i]; i++) {
    if (strstr(u, EXTRA_FOR[i])) return 0;
  }
  return 1;
}

static const TabCatInfo *find_tab_cat(const TabSearchCtx *ctx, const char *cid) {
  if (!cid || !*cid) return NULL;
  for (int i = 0; i < ctx->ncats; i++) {
    if (strcmp(ctx->cats[i].id, cid) == 0) return &ctx->cats[i];
  }
  return NULL;
}

static void on_tab_streams(int st, const unsigned char *body, size_t len, void *ud) {
  TabSearchCtx *ctx = ud;
  OtvSearchItem *items = NULL;
  int count = 0, cap = 0, rawCount = 0;

  if (st >= 200 && st < 300 && body) {
    cJSON *arr = net_json(body);
    const cJSON *el;
    cJSON_ArrayForEach(el, arr) {
      rawCount++;
      if (count >= 150000) break;
      const char *raw = js_str(el, "name", "");
      if (!*raw || xtream_is_dummy_header(raw) || xtream_is_gold_tv(raw)) continue;

      const char *cid = js_str(el, "category_id", "");
      const TabCatInfo *ci = find_tab_cat(ctx, cid);
      if (ci && !ci->keep) continue;

      if (count >= cap) {
        int ncap = cap ? cap * 2 : 4096;
        if (ncap > 150000) ncap = 150000;
        OtvSearchItem *ni = realloc(items, (size_t)ncap * sizeof(OtvSearchItem));
        if (!ni) break;
        items = ni;
        cap = ncap;
      }

      OtvSearchItem *it = &items[count++];
      memset(it, 0, sizeof *it);
      xtream_clean_title(raw, it->title, sizeof it->title);
      if (!it->title[0]) snprintf(it->title, sizeof it->title, "%s", raw);
      xtream_norm_match_title(raw, it->normTitle, sizeof it->normTitle);

      const char *catLabel = ci ? ci->name : (ctx->kind == 1 ? "Movie" : ctx->kind == 2 ? "TV Series" : "Live TV");
      snprintf(it->category, sizeof it->category, "%s", catLabel);

      if (ctx->kind == 1) {
        it->isVod = 1;
        it->streamId = (long)js_num(el, "stream_id", 0);
        const char *ext = js_str(el, "container_extension", "mp4");
        if (!*ext) ext = "mp4";
        snprintf(it->streamUrl, sizeof it->streamUrl, "%s/movie/%s/%s/%ld.%s",
                 ctx->cfg.serverUrl, ctx->cfg.username, ctx->cfg.password, it->streamId, ext);
        snprintf(it->logo, sizeof it->logo, "%s", js_str(el, "stream_icon", ""));
      } else if (ctx->kind == 2) {
        it->isSeries = 1;
        it->seriesId = (long)js_num(el, "series_id", 0);
        snprintf(it->logo, sizeof it->logo, "%s", js_str(el, "cover", ""));
      } else {
        it->streamId = (long)js_num(el, "stream_id", 0);
        snprintf(it->streamUrl, sizeof it->streamUrl, "%s/live/%s/%s/%ld.m3u8",
                 ctx->cfg.serverUrl, ctx->cfg.username, ctx->cfg.password, it->streamId);
        snprintf(it->logo, sizeof it->logo, "%s", js_str(el, "stream_icon", ""));
      }
      snprintf(it->releaseDate, sizeof it->releaseDate, "%s", js_str(el, "releaseDate", ""));
    }
    net_json_free(arr);
  }

  fprintf(stderr, "[search] indexed kind=%d status=%d bytes=%zu raw=%d kept=%d cats=%d\n",
          ctx->kind, st, len, rawCount, count, ctx->ncats);

  if (ctx->cb) ctx->cb(items, count, ctx->ud);
  else free(items);
  free(ctx->cats);
  free(ctx);
}

static void on_tab_cats(int st, const unsigned char *body, size_t len, void *ud) {
  (void)len;
  TabSearchCtx *ctx = ud;
  if (st >= 200 && st < 300 && body) {
    cJSON *cats = net_json(body);
    int n = cJSON_IsArray(cats) ? cJSON_GetArraySize(cats) : 0;
    if (n > 0) {
      ctx->cats = calloc((size_t)n, sizeof(TabCatInfo));
      const cJSON *c;
      cJSON_ArrayForEach(c, cats) {
        if (!ctx->cats || ctx->ncats >= n) break;
        const char *cid = js_str(c, "category_id", "");
        const char *cn = js_str(c, "category_name", "");
        if (!*cid) continue;
        TabCatInfo *ci = &ctx->cats[ctx->ncats++];
        snprintf(ci->id, sizeof ci->id, "%s", cid);
        snprintf(ci->name, sizeof ci->name, "%s", cn);
        ci->keep = (unsigned char)is_wanted_search_cat(cn, ctx->kind);
      }
    }
    net_json_free(cats);
  }

  char eu[256], ep[256], url[1024];
  url_encode(ctx->cfg.username, eu, sizeof eu);
  url_encode(ctx->cfg.password, ep, sizeof ep);
  const char *act = (ctx->kind == 0) ? "get_live_streams" : (ctx->kind == 1) ? "get_vod_streams" : "get_series";
  snprintf(url, sizeof url, "%s/player_api.php?username=%s&password=%s&action=%s",
           ctx->cfg.serverUrl, eu, ep, act);
  net_get_timeout(url, 60000, on_tab_streams, ctx);
}

void xtream_fetch_tab_search(int kind, XtreamSearchIndexCb cb, void *ud) {
  OtvConfig cfg;
  xtream_load_config(&cfg);
  if (!cfg.configured) {
    if (cb) cb(NULL, 0, ud);
    return;
  }
  TabSearchCtx *ctx = calloc(1, sizeof *ctx);
  ctx->cfg = cfg;
  normalize_url(cfg.serverUrl, ctx->cfg.serverUrl, sizeof ctx->cfg.serverUrl);
  ctx->kind = kind;
  ctx->cb = cb;
  ctx->ud = ud;

  char eu[256], ep[256], url[1024];
  url_encode(ctx->cfg.username, eu, sizeof eu);
  url_encode(ctx->cfg.password, ep, sizeof ep);
  const char *cact = (kind == 0) ? "get_live_categories" : (kind == 1) ? "get_vod_categories" : "get_series_categories";
  snprintf(url, sizeof url, "%s/player_api.php?username=%s&password=%s&action=%s",
           ctx->cfg.serverUrl, eu, ep, cact);
  net_get_timeout(url, 15000, on_tab_cats, ctx);
}

void xtream_fetch_all_search(XtreamSearchIndexCb cb, void *ud) {
  xtream_fetch_tab_search(1, cb, ud);
}
