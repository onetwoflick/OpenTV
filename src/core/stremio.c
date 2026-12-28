#include "core/stremio.h"
#include "core/net.h"
#include "core/store.h"
#include "cJSON.h"
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#define STREMIO_FULL_BASE_CAP  2048
#define STREMIO_FULL_QUERY_CAP 512

#define META_CACHE_MAX         32
#define META_CACHE_MIN_TTL     60
#define META_CACHE_MAX_TTL     86400
#define META_CACHE_DEFAULT_TTL 3600

static StremioAddon   g_addons[STREMIO_MAX_ADDONS];
static char           g_addonFullBase[STREMIO_MAX_ADDONS][STREMIO_FULL_BASE_CAP];
static char           g_addonFullQuery[STREMIO_MAX_ADDONS][STREMIO_FULL_QUERY_CAP];
static char           g_addonSubTypes[STREMIO_MAX_ADDONS][STREMIO_MAX_TYPES][24];
static int            g_addonSubNTypes[STREMIO_MAX_ADDONS];
static char           g_addonSubPfx[STREMIO_MAX_ADDONS][STREMIO_MAX_PFX][24];
static int            g_addonSubNPfx[STREMIO_MAX_ADDONS];
static int            g_nAddons = 0;
static StremioCatalog g_cats[STREMIO_MAX_CATS];
static char           g_catFullBase[STREMIO_MAX_CATS][STREMIO_FULL_BASE_CAP];
static char           g_catFullQuery[STREMIO_MAX_CATS][STREMIO_FULL_QUERY_CAP];
static int            g_nCats = 0;
static char           g_email[160];
static char           g_authKey[256];
static char           g_status[160];
static int            g_authExpired = 0;
static uint64_t       g_addonsHash = 0;
static int            g_inited = 0;
static unsigned       g_subGen = 0;
static unsigned       g_subReqIds[STREMIO_MAX_ADDONS];
static int            g_subReqCount = 0;

typedef struct {
  char               key[320];
  char              *json;
  size_t             len;
  uint64_t           addonHash;
  time_t             expiresAt;
  unsigned long long lruTick;
} MetaCacheEntry;

static MetaCacheEntry     g_metaCache[META_CACHE_MAX];
static unsigned long long g_metaLruTick = 0;

static uint64_t fnv1a_64(const char *s) {
  uint64_t h = 14695981039346656037ULL;
  if (!s) return h;
  for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
    h ^= (uint64_t)(*p);
    h *= 1099511628211ULL;
  }
  return h;
}

static int has_substr_ci(const char *hay, const char *needle) {
  if (!hay || !needle || !*needle) return 0;
  size_t nl = strlen(needle);
  for (const char *p = hay; *p; p++) {
    size_t i = 0;
    while (i < nl && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
      i++;
    }
    if (i == nl) return 1;
  }
  return 0;
}

static void url_encode_seg(const char *in, char *out, size_t cap) {
  static const char hex[] = "0123456789ABCDEF";
  if (!out || cap == 0) return;
  size_t o = 0;
  if (!in) { out[0] = 0; return; }
  for (const unsigned char *p = (const unsigned char *)in; *p && o + 4 < cap; p++) {
    if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') ||
        (*p >= '0' && *p <= '9') || *p == '-' || *p == '_' || *p == '.' || *p == '~') {
      out[o++] = (char)*p;
    } else {
      out[o++] = '%';
      out[o++] = hex[(*p >> 4) & 0xF];
      out[o++] = hex[*p & 0xF];
    }
  }
  out[o] = 0;
}

static void meta_cache_clear(void) {
  for (int i = 0; i < META_CACHE_MAX; i++) {
    if (g_metaCache[i].json) {
      free(g_metaCache[i].json);
      g_metaCache[i].json = NULL;
    }
    g_metaCache[i].key[0] = 0;
    g_metaCache[i].len = 0;
    g_metaCache[i].addonHash = 0;
    g_metaCache[i].expiresAt = 0;
    g_metaCache[i].lruTick = 0;
  }
}

static int meta_cache_clamp_ttl(int maxAge) {
  if (maxAge <= 0) return META_CACHE_DEFAULT_TTL;
  if (maxAge < META_CACHE_MIN_TTL) return META_CACHE_MIN_TTL;
  if (maxAge > META_CACHE_MAX_TTL) return META_CACHE_MAX_TTL;
  return maxAge;
}

#if defined(__GNUC__)
__attribute__((unused))
#endif
static const char *meta_cache_get(const char *key) {
  if (!key || !*key) return NULL;
  time_t now = time(NULL);
  for (int i = 0; i < META_CACHE_MAX; i++) {
    MetaCacheEntry *e = &g_metaCache[i];
    if (!e->json) continue;
    if (e->addonHash != g_addonsHash || now >= e->expiresAt) {
      free(e->json);
      e->json = NULL;
      e->key[0] = 0;
      continue;
    }
    if (strcmp(e->key, key) == 0) {
      e->lruTick = ++g_metaLruTick;
      return e->json;
    }
  }
  return NULL;
}

#if defined(__GNUC__)
__attribute__((unused))
#endif
static void meta_cache_put(const char *key, const char *json, int cacheMaxAgeSec) {
  if (!key || !*key || !json || !*json) return;
  size_t len = strlen(json);
  int ttl = meta_cache_clamp_ttl(cacheMaxAgeSec);
  time_t now = time(NULL);

  /* Extract cacheMaxAge from JSON if caller passed 0 */
  if (cacheMaxAgeSec <= 0) {
    cJSON *parsed = cJSON_Parse(json);
    if (parsed) {
      const cJSON *ma = cJSON_GetObjectItem(parsed, "cacheMaxAge");
      if (cJSON_IsNumber(ma) && ma->valuedouble > 0) {
        ttl = meta_cache_clamp_ttl((int)ma->valuedouble);
      }
      cJSON_Delete(parsed);
    }
  }

  int slot = -1;
  unsigned long long oldestTick = ~0ULL;
  for (int i = 0; i < META_CACHE_MAX; i++) {
    if (g_metaCache[i].json && strcmp(g_metaCache[i].key, key) == 0) {
      slot = i;
      break;
    }
    if (!g_metaCache[i].json && slot < 0) {
      slot = i;
    }
  }
  if (slot < 0) {
    for (int i = 0; i < META_CACHE_MAX; i++) {
      if (g_metaCache[i].lruTick < oldestTick) {
        oldestTick = g_metaCache[i].lruTick;
        slot = i;
      }
    }
  }
  if (slot < 0) slot = 0;

  MetaCacheEntry *e = &g_metaCache[slot];
  char *copy = malloc(len + 1);
  if (!copy) return;
  memcpy(copy, json, len + 1);
  if (e->json) free(e->json);
  e->json = copy;
  e->len = len;
  snprintf(e->key, sizeof e->key, "%s", key);
  e->addonHash = g_addonsHash;
  e->expiresAt = now + ttl;
  e->lruTick = ++g_metaLruTick;
}

static int is_auth_expired_resp(int httpStatus, const cJSON *j) {
  if (httpStatus == 401) return 1;
  if (!j) return 0;
  const cJSON *err = cJSON_GetObjectItem(j, "error");
  if (!cJSON_IsObject(err)) return 0;
  const cJSON *code = cJSON_GetObjectItem(err, "code");
  if (cJSON_IsNumber(code) && (int)code->valuedouble == 1) return 1;
  if (cJSON_IsString(code) && strcmp(code->valuestring, "1") == 0) return 1;
  const cJSON *msg = cJSON_GetObjectItem(err, "message");
  if (cJSON_IsString(msg) && has_substr_ci(msg->valuestring, "Session does not exist")) return 1;
  return 0;
}

static void split_transport_url(const char *raw, char *baseOut, size_t bCap, char *qOut, size_t qCap) {
  baseOut[0] = 0;
  qOut[0] = 0;
  if (!raw || !*raw) return;

  char tmp[2560];
  while (*raw == ' ' || *raw == '\t' || *raw == '\r' || *raw == '\n') raw++;
  if (strncasecmp(raw, "stremio://", 10) == 0) {
    snprintf(tmp, sizeof tmp, "https://%s", raw + 10);
  } else {
    snprintf(tmp, sizeof tmp, "%s", raw);
  }

  size_t len = strlen(tmp);
  while (len > 0 && (tmp[len - 1] == ' ' || tmp[len - 1] == '\t' || tmp[len - 1] == '\r' || tmp[len - 1] == '\n')) {
    tmp[--len] = 0;
  }
  char *hash = strchr(tmp, '#');
  if (hash) {
    *hash = 0;
    len = strlen(tmp);
  }
  char *q = strchr(tmp, '?');
  if (q) {
    snprintf(qOut, qCap, "%s", q);
    *q = 0;
    len = strlen(tmp);
  }
  const char *suf = "/manifest.json";
  size_t sl = strlen(suf);
  if (len >= sl && strcasecmp(tmp + len - sl, suf) == 0) {
    tmp[len - sl] = 0;
    len -= sl;
  }
  while (len > 0 && tmp[len - 1] == '/') {
    tmp[--len] = 0;
  }
  snprintf(baseOut, bCap, "%s", tmp);
}

void stremio_build_url(const char *baseUrl, const char *query, const char *path, char *out, size_t cap) {
  if (!out || cap == 0) return;
  out[0] = 0;
  if (!baseUrl || !*baseUrl || !path) return;

  const char *fullBase = baseUrl;
  const char *fullQuery = query;
  for (int i = 0; i < g_nAddons; i++) {
    if (baseUrl == g_addons[i].baseUrl) {
      if (g_addonFullBase[i][0]) fullBase = g_addonFullBase[i];
      if (!query || query == g_addons[i].query) fullQuery = g_addonFullQuery[i];
      break;
    }
  }
  if (fullBase == baseUrl) {
    for (int i = 0; i < g_nCats; i++) {
      if (baseUrl == g_cats[i].baseUrl) {
        if (g_catFullBase[i][0]) fullBase = g_catFullBase[i];
        if (!query || query == g_cats[i].query) fullQuery = g_catFullQuery[i];
        break;
      }
    }
  }

  size_t bl = strlen(fullBase);
  while (bl > 0 && fullBase[bl - 1] == '/') bl--;
  const char *sep = (path[0] == '/') ? "" : "/";
  snprintf(out, cap, "%.*s%s%s%s", (int)bl, fullBase, sep, path, (fullQuery && *fullQuery) ? fullQuery : "");
}

static void cat_store_key(const StremioCatalog *c, char *out, size_t cap) {
  snprintf(out, cap, "stremio_cat_%s_%s", c->type, c->id);
}

static int manifest_has_resource(const cJSON *resources, const char *want) {
  if (!cJSON_IsArray(resources) || !want) return 0;
  const cJSON *r;
  cJSON_ArrayForEach(r, resources) {
    if (cJSON_IsString(r) && strcasecmp(r->valuestring, want) == 0) return 1;
    if (cJSON_IsObject(r)) {
      const cJSON *nm = cJSON_GetObjectItem(r, "name");
      if (cJSON_IsString(nm) && strcasecmp(nm->valuestring, want) == 0) return 1;
    }
  }
  return 0;
}

static void parse_resource_meta(const cJSON *resources, const char *want,
                                char typesOut[][24], int *nTypesOut, int maxTypes,
                                char pfxOut[][24], int *nPfxOut, int maxPfx) {
  if (!cJSON_IsArray(resources) || !want) return;
  const cJSON *r;
  cJSON_ArrayForEach(r, resources) {
    if (!cJSON_IsObject(r)) continue;
    const cJSON *nm = cJSON_GetObjectItem(r, "name");
    if (!cJSON_IsString(nm) || strcasecmp(nm->valuestring, want) != 0) continue;
    const cJSON *types = cJSON_GetObjectItem(r, "types");
    if (cJSON_IsArray(types) && *nTypesOut == 0) {
      const cJSON *t;
      cJSON_ArrayForEach(t, types) {
        if (*nTypesOut >= maxTypes) break;
        if (cJSON_IsString(t) && *t->valuestring) {
          snprintf(typesOut[(*nTypesOut)++], 24, "%s", t->valuestring);
        }
      }
    }
    const cJSON *pfxs = cJSON_GetObjectItem(r, "idPrefixes");
    if (cJSON_IsArray(pfxs) && *nPfxOut == 0) {
      const cJSON *p;
      cJSON_ArrayForEach(p, pfxs) {
        if (*nPfxOut >= maxPfx) break;
        if (cJSON_IsString(p) && *p->valuestring) {
          snprintf(pfxOut[(*nPfxOut)++], 24, "%s", p->valuestring);
        }
      }
    }
  }
}

static void parse_addons_array(const cJSON *arr) {
  g_nAddons = 0;
  g_nCats = 0;
  memset(g_addonFullBase, 0, sizeof g_addonFullBase);
  memset(g_addonFullQuery, 0, sizeof g_addonFullQuery);
  memset(g_addonSubTypes, 0, sizeof g_addonSubTypes);
  memset(g_addonSubNTypes, 0, sizeof g_addonSubNTypes);
  memset(g_addonSubPfx, 0, sizeof g_addonSubPfx);
  memset(g_addonSubNPfx, 0, sizeof g_addonSubNPfx);
  memset(g_catFullBase, 0, sizeof g_catFullBase);
  memset(g_catFullQuery, 0, sizeof g_catFullQuery);
  if (!cJSON_IsArray(arr)) return;

  const cJSON *el;
  cJSON_ArrayForEach(el, arr) {
    if (g_nAddons >= STREMIO_MAX_ADDONS) break;
    const cJSON *tu = cJSON_GetObjectItem(el, "transportUrl");
    const cJSON *man = cJSON_GetObjectItem(el, "manifest");
    if (!cJSON_IsString(tu) || !*tu->valuestring || !cJSON_IsObject(man)) continue;
    /* Accept https://, http://, and stremio:// (rewritten to https://) */
    if (strncasecmp(tu->valuestring, "https://", 8) != 0 &&
        strncasecmp(tu->valuestring, "http://", 7) != 0 &&
        strncasecmp(tu->valuestring, "stremio://", 10) != 0) continue;

    StremioAddon *a = &g_addons[g_nAddons];
    memset(a, 0, sizeof *a);
    split_transport_url(tu->valuestring,
                        g_addonFullBase[g_nAddons], STREMIO_FULL_BASE_CAP,
                        g_addonFullQuery[g_nAddons], STREMIO_FULL_QUERY_CAP);
    snprintf(a->baseUrl, sizeof a->baseUrl, "%s", g_addonFullBase[g_nAddons]);
    snprintf(a->query, sizeof a->query, "%s", g_addonFullQuery[g_nAddons]);

    const cJSON *id = cJSON_GetObjectItem(man, "id");
    const cJSON *nm = cJSON_GetObjectItem(man, "name");
    if (cJSON_IsString(id)) snprintf(a->id, sizeof a->id, "%s", id->valuestring);
    if (cJSON_IsString(nm)) snprintf(a->name, sizeof a->name, "%s", nm->valuestring);

    const cJSON *res = cJSON_GetObjectItem(man, "resources");
    a->hasStream = manifest_has_resource(res, "stream");
    a->hasCatalog = manifest_has_resource(res, "catalog");
    a->hasMeta = manifest_has_resource(res, "meta");
    a->hasSubtitles = manifest_has_resource(res, "subtitles");

    const cJSON *types = cJSON_GetObjectItem(man, "types");
    if (cJSON_IsArray(types)) {
      const cJSON *t;
      cJSON_ArrayForEach(t, types) {
        if (a->ntypes >= STREMIO_MAX_TYPES) break;
        if (cJSON_IsString(t) && *t->valuestring) {
          snprintf(a->types[a->ntypes++], sizeof a->types[0], "%s", t->valuestring);
        }
      }
    }

    const cJSON *pfxs = cJSON_GetObjectItem(man, "idPrefixes");
    if (cJSON_IsArray(pfxs)) {
      const cJSON *p;
      cJSON_ArrayForEach(p, pfxs) {
        if (a->nprefixes >= STREMIO_MAX_PFX) break;
        if (cJSON_IsString(p) && *p->valuestring) {
          snprintf(a->idPrefixes[a->nprefixes++], sizeof a->idPrefixes[0], "%s", p->valuestring);
        }
      }
    }

    /* Fall back to stream resource-level types/idPrefixes when omitted at top level */
    if (a->hasStream) {
      parse_resource_meta(res, "stream", a->types, &a->ntypes, STREMIO_MAX_TYPES,
                          a->idPrefixes, &a->nprefixes, STREMIO_MAX_PFX);
    }

    /* Track subtitle resource-level types/idPrefixes in parallel arrays (no ABI break) */
    if (a->hasSubtitles) {
      parse_resource_meta(res, "subtitles",
                          g_addonSubTypes[g_nAddons], &g_addonSubNTypes[g_nAddons], STREMIO_MAX_TYPES,
                          g_addonSubPfx[g_nAddons], &g_addonSubNPfx[g_nAddons], STREMIO_MAX_PFX);
    }

    /* Parse catalogs[] declared by this addon */
    const cJSON *cats = cJSON_GetObjectItem(man, "catalogs");
    if (cJSON_IsArray(cats)) {
      const cJSON *c;
      cJSON_ArrayForEach(c, cats) {
        if (g_nCats >= STREMIO_MAX_CATS) break;
        const cJSON *cid = cJSON_GetObjectItem(c, "id");
        const cJSON *cty = cJSON_GetObjectItem(c, "type");
        const cJSON *cnm = cJSON_GetObjectItem(c, "name");
        if (!cJSON_IsString(cid) || !*cid->valuestring || !cJSON_IsString(cty) || !*cty->valuestring) continue;
        /* Skip catalogs that require search or any other extra parameter (matches Stremio Origin addons.c). */
        int isSearchOnly = 0;
        int hasSearch = 0, hasSkip = 0;
        const cJSON *extra = cJSON_GetObjectItem(c, "extra");
        if (cJSON_IsArray(extra)) {
          const cJSON *ex;
          cJSON_ArrayForEach(ex, extra) {
            const cJSON *en = cJSON_GetObjectItem(ex, "name");
            const cJSON *rq = cJSON_GetObjectItem(ex, "isRequired");
            if (!cJSON_IsString(en)) continue;
            if (cJSON_IsTrue(rq)) { isSearchOnly = 1; break; }
            if (strcmp(en->valuestring, "search") == 0) hasSearch = 1;
            if (strcmp(en->valuestring, "skip") == 0) hasSkip = 1;
          }
        }
        /* Legacy manifest form: extraRequired[] / extraSupported[] */
        const cJSON *erq = cJSON_GetObjectItem(c, "extraRequired");
        if (cJSON_IsArray(erq) && cJSON_GetArraySize(erq) > 0) isSearchOnly = 1;
        const cJSON *esup = cJSON_GetObjectItem(c, "extraSupported");
        if (cJSON_IsArray(esup)) {
          const cJSON *ex;
          cJSON_ArrayForEach(ex, esup) {
            if (!cJSON_IsString(ex)) continue;
            if (strcmp(ex->valuestring, "search") == 0) hasSearch = 1;
            if (strcmp(ex->valuestring, "skip") == 0) hasSkip = 1;
          }
        }
        if (isSearchOnly) continue;

        /* Skip duplicate type+id catalogs */
        int dup = 0;
        for (int k = 0; k < g_nCats; k++) {
          if (strcmp(g_cats[k].id, cid->valuestring) == 0 && strcmp(g_cats[k].type, cty->valuestring) == 0) { dup = 1; break; }
        }
        if (dup) continue;
        StremioCatalog *sc = &g_cats[g_nCats];
        memset(sc, 0, sizeof *sc);
        snprintf(sc->id, sizeof sc->id, "%s", cid->valuestring);
        snprintf(sc->type, sizeof sc->type, "%s", cty->valuestring);
        snprintf(sc->name, sizeof sc->name, "%s", (cJSON_IsString(cnm) && *cnm->valuestring) ? cnm->valuestring : cid->valuestring);
        snprintf(g_catFullBase[g_nCats], STREMIO_FULL_BASE_CAP, "%s", g_addonFullBase[g_nAddons]);
        snprintf(g_catFullQuery[g_nCats], STREMIO_FULL_QUERY_CAP, "%s", g_addonFullQuery[g_nAddons]);
        snprintf(sc->baseUrl, sizeof sc->baseUrl, "%s", a->baseUrl);
        snprintf(sc->query, sizeof sc->query, "%s", a->query);
        snprintf(sc->addonName, sizeof sc->addonName, "%s", a->name[0] ? a->name : a->id);
        sc->hasSearch = hasSearch;
        sc->hasSkip = hasSkip;
        char sk[128];
        cat_store_key(sc, sk, sizeof sk);
        /* Anti-clutter default: third-party addon catalogs stay OFF until explicitly enabled by user. */
        sc->enabled = (strcmp(store_get(sk, "off"), "on") == 0);
        g_nCats++;
      }
    }
    g_nAddons++;
  }
}

void stremio_init(void) {
  if (g_inited) return;
  g_inited = 1;
  snprintf(g_email, sizeof g_email, "%s", store_get("stremio_email", ""));
  snprintf(g_authKey, sizeof g_authKey, "%s", store_get("stremio_auth_key", ""));
  g_authExpired = (strcmp(store_get("stremio_auth_expired", "0"), "1") == 0);
  const char *cached = store_get("stremio_addons_json", "");
  if (cached && *cached) {
    g_addonsHash = fnv1a_64(cached);
    cJSON *j = cJSON_Parse(cached);
    if (j) {
      parse_addons_array(j);
      cJSON_Delete(j);
    }
  }
  if (g_authExpired && g_authKey[0]) {
    snprintf(g_status, sizeof g_status, "Stremio session expired — sign in again");
  } else if (g_authKey[0]) {
    snprintf(g_status, sizeof g_status, "%d stream · %d sub · %d catalog synced",
             stremio_stream_addon_count(), stremio_subtitle_addon_count(), stremio_catalog_count());
  } else {
    snprintf(g_status, sizeof g_status, "Not signed in");
  }
}

int stremio_has_auth(void) { stremio_init(); return g_authKey[0] != 0; }
int stremio_auth_expired(void) { stremio_init(); return g_authExpired; }
void stremio_set_auth_expired(int expired) {
  stremio_init();
  g_authExpired = expired ? 1 : 0;
  store_set("stremio_auth_expired", g_authExpired ? "1" : "0");
}
const char *stremio_email(void) { stremio_init(); return g_email; }
const char *stremio_auth_key(void) { stremio_init(); return g_authKey; }
const char *stremio_status_msg(void) { stremio_init(); return g_status; }

void stremio_set_auth_key(const char *key) {
  stremio_init();
  snprintf(g_authKey, sizeof g_authKey, "%s", key ? key : "");
  store_set("stremio_auth_key", g_authKey);
  if (g_authKey[0]) stremio_set_auth_expired(0);
  snprintf(g_status, sizeof g_status, g_authKey[0] ? "AuthKey saved — tap Sync Addons" : "Not signed in");
}

void stremio_logout(void) {
  stremio_init();
  stremio_cancel_subtitles();
  g_email[0] = 0;
  g_authKey[0] = 0;
  g_authExpired = 0;
  g_addonsHash = 0;
  g_nAddons = 0;
  g_nCats = 0;
  memset(g_addonFullBase, 0, sizeof g_addonFullBase);
  memset(g_addonFullQuery, 0, sizeof g_addonFullQuery);
  memset(g_addonSubTypes, 0, sizeof g_addonSubTypes);
  memset(g_addonSubNTypes, 0, sizeof g_addonSubNTypes);
  memset(g_addonSubPfx, 0, sizeof g_addonSubPfx);
  memset(g_addonSubNPfx, 0, sizeof g_addonSubNPfx);
  memset(g_catFullBase, 0, sizeof g_catFullBase);
  memset(g_catFullQuery, 0, sizeof g_catFullQuery);
  meta_cache_clear();
  store_set("stremio_email", "");
  store_set("stremio_auth_key", "");
  store_set("stremio_auth_expired", "0");
  store_set("stremio_addons_json", "");
  store_set("stremio_addons_hash", "");
  snprintf(g_status, sizeof g_status, "Signed out");
}

typedef struct { StremioAuthCb cb; void *ud; } LoginCtx;

static void on_login_resp(int st, const unsigned char *body, size_t len, void *ud) {
  (void)len;
  LoginCtx *ctx = ud;
  cJSON *j = body ? net_json(body) : NULL;
  if (is_auth_expired_resp(st, j)) {
    const cJSON *err = j ? cJSON_GetObjectItem(j, "error") : NULL;
    const cJSON *em = err ? cJSON_GetObjectItem(err, "message") : NULL;
    stremio_set_auth_expired(1);
    snprintf(g_status, sizeof g_status, "%s",
             (cJSON_IsString(em) && *em->valuestring) ? em->valuestring : "Login failed (HTTP 401)");
    if (j) net_json_free(j);
    if (ctx->cb) ctx->cb(0, g_status, ctx->ud);
    free(ctx);
    return;
  }
  if (st < 200 || st >= 300 || !body) {
    snprintf(g_status, sizeof g_status, "Login failed (HTTP %d)", st);
    if (j) net_json_free(j);
    if (ctx->cb) ctx->cb(0, g_status, ctx->ud);
    free(ctx);
    return;
  }
  const cJSON *res = j ? cJSON_GetObjectItem(j, "result") : NULL;
  const cJSON *key = res ? cJSON_GetObjectItem(res, "authKey") : NULL;
  if (!cJSON_IsString(key) || !*key->valuestring) {
    const cJSON *err = j ? cJSON_GetObjectItem(j, "error") : NULL;
    const cJSON *em = err ? cJSON_GetObjectItem(err, "message") : NULL;
    snprintf(g_status, sizeof g_status, "%s", (cJSON_IsString(em) && *em->valuestring) ? em->valuestring : "Invalid email or password");
    if (j) net_json_free(j);
    if (ctx->cb) ctx->cb(0, g_status, ctx->ud);
    free(ctx);
    return;
  }
  snprintf(g_authKey, sizeof g_authKey, "%s", key->valuestring);
  store_set("stremio_auth_key", g_authKey);
  stremio_set_auth_expired(0);
  if (j) net_json_free(j);
  snprintf(g_status, sizeof g_status, "Signed in — syncing addons...");
  if (ctx->cb) ctx->cb(1, NULL, ctx->ud);
  free(ctx);
}

void stremio_login(const char *email, const char *password, StremioAuthCb cb, void *ud) {
  stremio_init();
  if (!email || !*email || !password || !*password) {
    snprintf(g_status, sizeof g_status, "Enter email and password");
    if (cb) cb(0, g_status, ud);
    return;
  }
  snprintf(g_email, sizeof g_email, "%s", email);
  store_set("stremio_email", g_email);
  snprintf(g_status, sizeof g_status, "Signing in...");

  cJSON *obj = cJSON_CreateObject();
  cJSON_AddStringToObject(obj, "type", "Login");
  cJSON_AddStringToObject(obj, "email", email);
  cJSON_AddStringToObject(obj, "password", password);
  cJSON_AddBoolToObject(obj, "facebook", 0);
  char *payload = cJSON_PrintUnformatted(obj);
  cJSON_Delete(obj);
  if (!payload) {
    if (cb) cb(0, "Out of memory", ud);
    return;
  }
  LoginCtx *ctx = calloc(1, sizeof *ctx);
  ctx->cb = cb; ctx->ud = ud;
  net_post_json(STREMIO_API_BASE "/api/login", payload, on_login_resp, ctx);
  free(payload);
}

typedef struct { StremioSyncCb cb; void *ud; } SyncCtx;

static void on_sync_resp(int st, const unsigned char *body, size_t len, void *ud) {
  (void)len;
  SyncCtx *ctx = ud;
  cJSON *j = body ? net_json(body) : NULL;
  if (is_auth_expired_resp(st, j)) {
    stremio_set_auth_expired(1);
    snprintf(g_status, sizeof g_status, "Stremio session expired — sign in again");
    if (j) net_json_free(j);
    if (ctx->cb) ctx->cb(0, g_status, 0, 0, 0, ctx->ud);
    free(ctx);
    return;
  }
  if (st < 200 || st >= 300 || !body) {
    snprintf(g_status, sizeof g_status, "Addon sync failed (HTTP %d)", st);
    if (j) net_json_free(j);
    if (ctx->cb) ctx->cb(0, g_status, 0, 0, 0, ctx->ud);
    free(ctx);
    return;
  }
  const cJSON *res = j ? cJSON_GetObjectItem(j, "result") : NULL;
  const cJSON *addons = res ? cJSON_GetObjectItem(res, "addons") : NULL;
  if (!cJSON_IsArray(addons)) {
    snprintf(g_status, sizeof g_status, "Sync returned no addons");
    if (j) net_json_free(j);
    if (ctx->cb) ctx->cb(0, g_status, 0, 0, 0, ctx->ud);
    free(ctx);
    return;
  }
  stremio_set_auth_expired(0);
  char *saved = cJSON_PrintUnformatted(addons);
  uint64_t newHash = saved ? fnv1a_64(saved) : 0;
  int changed = (newHash != g_addonsHash) || (g_nAddons == 0 && cJSON_GetArraySize(addons) > 0);
  if (changed) {
    parse_addons_array(addons);
    g_addonsHash = newHash;
    meta_cache_clear();
    if (saved) {
      store_set("stremio_addons_json", saved);
      char hbuf[32];
      snprintf(hbuf, sizeof hbuf, "%016llx", (unsigned long long)newHash);
      store_set("stremio_addons_hash", hbuf);
    }
  }
  if (saved) free(saved);
  if (j) net_json_free(j);

  int ns = stremio_stream_addon_count();
  int nsub = stremio_subtitle_addon_count();
  int nc = stremio_catalog_count();
  snprintf(g_status, sizeof g_status, changed ? "Synced: %d stream · %d sub · %d catalog"
                                             : "Up to date: %d stream · %d sub · %d catalog",
           ns, nsub, nc);
  if (ctx->cb) ctx->cb(1, NULL, g_nAddons, ns, nc, ctx->ud);
  free(ctx);
}

void stremio_sync_addons(StremioSyncCb cb, void *ud) {
  stremio_init();
  if (!g_authKey[0]) {
    snprintf(g_status, sizeof g_status, "Sign in or enter AuthKey first");
    if (cb) cb(0, g_status, 0, 0, 0, ud);
    return;
  }
  snprintf(g_status, sizeof g_status, "Syncing addons...");
  cJSON *obj = cJSON_CreateObject();
  cJSON_AddStringToObject(obj, "type", "AddonCollectionGet");
  cJSON_AddStringToObject(obj, "authKey", g_authKey);
  cJSON_AddBoolToObject(obj, "update", 1);
  char *payload = cJSON_PrintUnformatted(obj);
  cJSON_Delete(obj);
  if (!payload) {
    if (cb) cb(0, "Out of memory", 0, 0, 0, ud);
    return;
  }
  SyncCtx *ctx = calloc(1, sizeof *ctx);
  ctx->cb = cb; ctx->ud = ud;
  net_post_json(STREMIO_API_BASE "/api/addonCollectionGet", payload, on_sync_resp, ctx);
  free(payload);
}

int stremio_addon_count(void) { stremio_init(); return g_nAddons; }
const StremioAddon *stremio_addon_get(int idx) {
  stremio_init();
  return (idx >= 0 && idx < g_nAddons) ? &g_addons[idx] : NULL;
}
int stremio_stream_addon_count(void) {
  stremio_init();
  int n = 0;
  for (int i = 0; i < g_nAddons; i++) if (g_addons[i].hasStream) n++;
  return n;
}
int stremio_subtitle_addon_count(void) {
  stremio_init();
  int n = 0;
  for (int i = 0; i < g_nAddons; i++) if (g_addons[i].hasSubtitles) n++;
  return n;
}
int stremio_catalog_count(void) { stremio_init(); return g_nCats; }
int stremio_enabled_catalog_count(void) {
  stremio_init();
  int n = 0;
  for (int i = 0; i < g_nCats; i++) if (g_cats[i].enabled) n++;
  return n;
}
const StremioCatalog *stremio_catalog_get(int idx) {
  stremio_init();
  return (idx >= 0 && idx < g_nCats) ? &g_cats[idx] : NULL;
}
void stremio_catalog_toggle(int idx) {
  stremio_init();
  if (idx < 0 || idx >= g_nCats) return;
  g_cats[idx].enabled = !g_cats[idx].enabled;
  char sk[128];
  cat_store_key(&g_cats[idx], sk, sizeof sk);
  store_set(sk, g_cats[idx].enabled ? "on" : "off");
}

int stremio_addon_cat_count(int addonIdx) {
  stremio_init();
  if (addonIdx < 0 || addonIdx >= g_nAddons) return 0;
  int n = 0;
  for (int i = 0; i < g_nCats; i++) {
    if (strcmp(g_catFullBase[i], g_addonFullBase[addonIdx]) == 0) n++;
  }
  return n;
}

int stremio_addon_any_cat_enabled(int addonIdx) {
  stremio_init();
  if (addonIdx < 0 || addonIdx >= g_nAddons) return 0;
  for (int i = 0; i < g_nCats; i++) {
    if (strcmp(g_catFullBase[i], g_addonFullBase[addonIdx]) == 0 && g_cats[i].enabled) return 1;
  }
  return 0;
}

void stremio_addon_toggle_all_cats(int addonIdx) {
  stremio_init();
  if (addonIdx < 0 || addonIdx >= g_nAddons) return;
  int target = stremio_addon_any_cat_enabled(addonIdx) ? 0 : 1;
  for (int i = 0; i < g_nCats; i++) {
    if (strcmp(g_catFullBase[i], g_addonFullBase[addonIdx]) == 0) {
      g_cats[i].enabled = target;
      char sk[128];
      cat_store_key(&g_cats[i], sk, sizeof sk);
      store_set(sk, target ? "on" : "off");
    }
  }
}

int stremio_addon_matches(const StremioAddon *a, const char *type, const char *id) {
  if (!a || !a->hasStream || !type || !id) return 0;
  if (a->ntypes > 0) {
    int ok = 0;
    for (int i = 0; i < a->ntypes; i++) {
      if (strcasecmp(a->types[i], type) == 0) { ok = 1; break; }
    }
    if (!ok) return 0;
  }
  if (a->nprefixes > 0) {
    int ok = 0;
    for (int i = 0; i < a->nprefixes; i++) {
      size_t pl = strlen(a->idPrefixes[i]);
      if (pl > 0 && strncmp(id, a->idPrefixes[i], pl) == 0) { ok = 1; break; }
    }
    if (!ok) return 0;
  }
  return 1;
}

int stremio_addon_matches_subtitles(const StremioAddon *a, const char *type, const char *id) {
  if (!a || !a->hasSubtitles || !type || !*type || !id || !*id) return 0;
  int idx = -1;
  if (a >= g_addons && a < g_addons + g_nAddons) {
    idx = (int)(a - g_addons);
  }
  if (idx >= 0 && g_addonSubNTypes[idx] > 0) {
    int ok = 0;
    for (int i = 0; i < g_addonSubNTypes[idx]; i++) {
      if (strcasecmp(g_addonSubTypes[idx][i], type) == 0) { ok = 1; break; }
    }
    if (!ok) return 0;
  } else if (a->ntypes > 0) {
    int ok = 0;
    for (int i = 0; i < a->ntypes; i++) {
      if (strcasecmp(a->types[i], type) == 0) { ok = 1; break; }
    }
    if (!ok) return 0;
  }
  if (idx >= 0 && g_addonSubNPfx[idx] > 0) {
    int ok = 0;
    for (int i = 0; i < g_addonSubNPfx[idx]; i++) {
      size_t pl = strlen(g_addonSubPfx[idx][i]);
      if (pl > 0 && strncmp(id, g_addonSubPfx[idx][i], pl) == 0) { ok = 1; break; }
    }
    if (!ok) return 0;
  } else if (a->nprefixes > 0) {
    int ok = 0;
    for (int i = 0; i < a->nprefixes; i++) {
      size_t pl = strlen(a->idPrefixes[i]);
      if (pl > 0 && strncmp(id, a->idPrefixes[i], pl) == 0) { ok = 1; break; }
    }
    if (!ok) return 0;
  }
  return 1;
}

typedef struct {
  unsigned      gen;
  int           pending;
  int           anyOk;
  OtvSubtitle   subs[OTV_SUB_MAX];
  int           nsubs;
  StremioSubsCb cb;
  void         *ud;
} SubsCtx;

typedef struct {
  SubsCtx *shared;
  char     addonName[64];
} SubReqCtx;

static void build_subtitle_path(const char *type, const char *id, int season, int episode,
                                const char *extra, char *out, size_t cap) {
  char encType[64], encId[256];
  url_encode_seg(type, encType, sizeof encType);
  url_encode_seg(id, encId, sizeof encId);

  char epId[320];
  if (strcasecmp(type, "series") == 0 && season > 0 && episode > 0) {
    char suffix[48];
    snprintf(suffix, sizeof suffix, ":%d:%d", season, episode);
    size_t il = strlen(id), sl = strlen(suffix);
    if (il >= sl && strcmp(id + il - sl, suffix) == 0) {
      snprintf(epId, sizeof epId, "%s", encId);
    } else {
      snprintf(epId, sizeof epId, "%s:%d:%d", encId, season, episode);
    }
  } else {
    snprintf(epId, sizeof epId, "%s", encId);
  }

  if (extra && *extra) {
    snprintf(out, cap, "/subtitles/%s/%s/%s.json", encType, epId, extra);
  } else {
    snprintf(out, cap, "/subtitles/%s/%s.json", encType, epId);
  }
}

static void on_sub_resp(int st, const unsigned char *body, size_t len, void *ud) {
  (void)len;
  SubReqCtx *rq = ud;
  SubsCtx *ctx = rq->shared;
  if (ctx->gen == g_subGen && st >= 200 && st < 300 && body) {
    cJSON *j = net_json(body);
    const cJSON *arr = j ? cJSON_GetObjectItem(j, "subtitles") : NULL;
    if (cJSON_IsArray(arr)) {
      ctx->anyOk = 1;
      const cJSON *el;
      cJSON_ArrayForEach(el, arr) {
        if (ctx->nsubs >= OTV_SUB_MAX) break;
        if (!cJSON_IsObject(el)) continue;
        const cJSON *u = cJSON_GetObjectItem(el, "url");
        if (!cJSON_IsString(u) || !*u->valuestring) continue;
        if (strncasecmp(u->valuestring, "http://", 7) != 0 &&
            strncasecmp(u->valuestring, "https://", 8) != 0) continue;

        /* Dedupe by URL */
        int dup = 0;
        for (int k = 0; k < ctx->nsubs; k++) {
          if (strcmp(ctx->subs[k].url, u->valuestring) == 0) { dup = 1; break; }
        }
        if (dup) continue;

        OtvSubtitle *dst = &ctx->subs[ctx->nsubs++];
        memset(dst, 0, sizeof *dst);
        const cJSON *sid = cJSON_GetObjectItem(el, "id");
        const cJSON *lang = cJSON_GetObjectItem(el, "lang");
        const cJSON *lbl = cJSON_GetObjectItem(el, "label");
        const cJSON *nm = cJSON_GetObjectItem(el, "name");

        if (cJSON_IsString(sid) && *sid->valuestring) {
          snprintf(dst->id, sizeof dst->id, "%s", sid->valuestring);
        }
        snprintf(dst->url, sizeof dst->url, "%s", u->valuestring);
        snprintf(dst->lang, sizeof dst->lang, "%s",
                 (cJSON_IsString(lang) && *lang->valuestring) ? lang->valuestring : "und");
        const char *labelText = (cJSON_IsString(lbl) && *lbl->valuestring) ? lbl->valuestring
                              : (cJSON_IsString(nm) && *nm->valuestring) ? nm->valuestring
                              : (dst->lang[0] ? dst->lang : rq->addonName);
        snprintf(dst->label, sizeof dst->label, "%s", labelText);
      }
    }
    if (j) net_json_free(j);
  }
  free(rq);

  ctx->pending--;
  if (ctx->pending <= 0) {
    if (ctx->gen == g_subGen) {
      g_subReqCount = 0;
      if (ctx->cb) {
        int ok = (ctx->nsubs > 0 || ctx->anyOk);
        ctx->cb(ok, ok ? NULL : "No subtitles found", ctx->subs, ctx->nsubs, ctx->ud);
      }
    }
    free(ctx);
  }
}

void stremio_cancel_subtitles(void) {
  g_subGen++;
  for (int i = 0; i < g_subReqCount; i++) {
    if (g_subReqIds[i]) net_cancel(g_subReqIds[i]);
    g_subReqIds[i] = 0;
  }
  g_subReqCount = 0;
}

void stremio_fetch_subtitles(const char *type, const char *id, int season, int episode,
                             StremioSubsCb cb, void *ud) {
  stremio_init();
  stremio_cancel_subtitles();
  if (!type || !*type || !id || !*id) {
    if (cb) cb(0, "Invalid subtitle lookup", NULL, 0, ud);
    return;
  }

  char path[512];
  build_subtitle_path(type, id, season, episode, NULL, path, sizeof path);

  SubsCtx *ctx = calloc(1, sizeof *ctx);
  if (!ctx) {
    if (cb) cb(0, "Out of memory", NULL, 0, ud);
    return;
  }
  ctx->gen = g_subGen;
  ctx->cb = cb;
  ctx->ud = ud;

  for (int i = 0; i < g_nAddons; i++) {
    const StremioAddon *a = &g_addons[i];
    if (!stremio_addon_matches_subtitles(a, type, id)) continue;
    char url[STREMIO_FULL_BASE_CAP + STREMIO_FULL_QUERY_CAP + 512];
    stremio_build_url(a->baseUrl, a->query, path, url, sizeof url);
    if (!url[0]) continue;
    SubReqCtx *rq = calloc(1, sizeof *rq);
    if (!rq) continue;
    rq->shared = ctx;
    snprintf(rq->addonName, sizeof rq->addonName, "%s", a->name[0] ? a->name : a->id);
    ctx->pending++;
    unsigned rid = net_get_timeout(url, 12000, on_sub_resp, rq);
    if (g_subReqCount < STREMIO_MAX_ADDONS) {
      g_subReqIds[g_subReqCount++] = rid;
    }
  }

  if (ctx->pending == 0) {
    if (cb) cb(0, "No subtitle addons match", NULL, 0, ud);
    free(ctx);
  }
}
