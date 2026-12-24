#include "core/stremio.h"
#include "core/net.h"
#include "core/store.h"
#include "cJSON.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static StremioAddon   g_addons[STREMIO_MAX_ADDONS];
static int            g_nAddons = 0;
static StremioCatalog g_cats[STREMIO_MAX_CATS];
static int            g_nCats = 0;
static char           g_email[160];
static char           g_authKey[256];
static char           g_status[160];
static int            g_inited = 0;

static void split_transport_url(const char *raw, char *baseOut, size_t bCap, char *qOut, size_t qCap) {
  baseOut[0] = 0;
  qOut[0] = 0;
  if (!raw || !*raw) return;

  char tmp[576];
  snprintf(tmp, sizeof tmp, "%s", raw);
  char *q = strchr(tmp, '?');
  if (q) {
    snprintf(qOut, qCap, "%s", q);
    *q = 0;
  }
  const char *suf = "/manifest.json";
  size_t len = strlen(tmp), sl = strlen(suf);
  if (len >= sl && strcasecmp(tmp + len - sl, suf) == 0) tmp[len - sl] = 0;
  while (len > 0 && tmp[strlen(tmp) - 1] == '/') {
    tmp[strlen(tmp) - 1] = 0;
    len--;
  }
  snprintf(baseOut, bCap, "%s", tmp);
}

void stremio_build_url(const char *baseUrl, const char *query, const char *path, char *out, size_t cap) {
  if (!out || cap == 0) return;
  out[0] = 0;
  if (!baseUrl || !*baseUrl || !path) return;
  snprintf(out, cap, "%s%s%s", baseUrl, path, (query && *query) ? query : "");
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

static void parse_addons_array(const cJSON *arr) {
  g_nAddons = 0;
  g_nCats = 0;
  if (!cJSON_IsArray(arr)) return;

  const cJSON *el;
  cJSON_ArrayForEach(el, arr) {
    if (g_nAddons >= STREMIO_MAX_ADDONS) break;
    const cJSON *tu = cJSON_GetObjectItem(el, "transportUrl");
    const cJSON *man = cJSON_GetObjectItem(el, "manifest");
    if (!cJSON_IsString(tu) || !*tu->valuestring || !cJSON_IsObject(man)) continue;
    /* Only accept http/https transport URLs */
    if (strncasecmp(tu->valuestring, "https://", 8) != 0 &&
        strncasecmp(tu->valuestring, "http://", 7) != 0) continue;

    StremioAddon *a = &g_addons[g_nAddons];
    memset(a, 0, sizeof *a);
    split_transport_url(tu->valuestring, a->baseUrl, sizeof a->baseUrl, a->query, sizeof a->query);

    const cJSON *id = cJSON_GetObjectItem(man, "id");
    const cJSON *nm = cJSON_GetObjectItem(man, "name");
    if (cJSON_IsString(id)) snprintf(a->id, sizeof a->id, "%s", id->valuestring);
    if (cJSON_IsString(nm)) snprintf(a->name, sizeof a->name, "%s", nm->valuestring);

    const cJSON *res = cJSON_GetObjectItem(man, "resources");
    a->hasStream = manifest_has_resource(res, "stream");
    a->hasCatalog = manifest_has_resource(res, "catalog");
    a->hasMeta = manifest_has_resource(res, "meta");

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
  const char *cached = store_get("stremio_addons_json", "");
  if (cached && *cached) {
    cJSON *j = cJSON_Parse(cached);
    if (j) {
      parse_addons_array(j);
      cJSON_Delete(j);
    }
  }
  if (g_authKey[0]) {
    snprintf(g_status, sizeof g_status, "%d stream · %d catalog synced",
             stremio_stream_addon_count(), stremio_catalog_count());
  } else {
    snprintf(g_status, sizeof g_status, "Not signed in");
  }
}

int stremio_has_auth(void) { stremio_init(); return g_authKey[0] != 0; }
const char *stremio_email(void) { stremio_init(); return g_email; }
const char *stremio_auth_key(void) { stremio_init(); return g_authKey; }
const char *stremio_status_msg(void) { stremio_init(); return g_status; }

void stremio_set_auth_key(const char *key) {
  stremio_init();
  snprintf(g_authKey, sizeof g_authKey, "%s", key ? key : "");
  store_set("stremio_auth_key", g_authKey);
  snprintf(g_status, sizeof g_status, g_authKey[0] ? "AuthKey saved — tap Sync Addons" : "Not signed in");
}

void stremio_logout(void) {
  stremio_init();
  g_email[0] = 0;
  g_authKey[0] = 0;
  g_nAddons = 0;
  g_nCats = 0;
  store_set("stremio_email", "");
  store_set("stremio_auth_key", "");
  store_set("stremio_addons_json", "");
  snprintf(g_status, sizeof g_status, "Signed out");
}

typedef struct { StremioAuthCb cb; void *ud; } LoginCtx;

static void on_login_resp(int st, const unsigned char *body, size_t len, void *ud) {
  (void)len;
  LoginCtx *ctx = ud;
  if (st < 200 || st >= 300 || !body) {
    snprintf(g_status, sizeof g_status, "Login failed (HTTP %d)", st);
    if (ctx->cb) ctx->cb(0, g_status, ctx->ud);
    free(ctx);
    return;
  }
  cJSON *j = net_json(body);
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
  if (st < 200 || st >= 300 || !body) {
    snprintf(g_status, sizeof g_status, "Addon sync failed (HTTP %d)", st);
    if (ctx->cb) ctx->cb(0, g_status, 0, 0, 0, ctx->ud);
    free(ctx);
    return;
  }
  cJSON *j = net_json(body);
  const cJSON *res = j ? cJSON_GetObjectItem(j, "result") : NULL;
  const cJSON *addons = res ? cJSON_GetObjectItem(res, "addons") : NULL;
  if (!cJSON_IsArray(addons)) {
    snprintf(g_status, sizeof g_status, "Sync returned no addons");
    if (j) net_json_free(j);
    if (ctx->cb) ctx->cb(0, g_status, 0, 0, 0, ctx->ud);
    free(ctx);
    return;
  }
  parse_addons_array(addons);
  char *saved = cJSON_PrintUnformatted(addons);
  if (saved) {
    store_set("stremio_addons_json", saved);
    free(saved);
  }
  if (j) net_json_free(j);

  int ns = stremio_stream_addon_count();
  int nc = stremio_catalog_count();
  snprintf(g_status, sizeof g_status, "Synced: %d stream · %d catalog", ns, nc);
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
  const StremioAddon *a = stremio_addon_get(addonIdx);
  if (!a) return 0;
  int n = 0;
  for (int i = 0; i < g_nCats; i++) {
    if (strcmp(g_cats[i].baseUrl, a->baseUrl) == 0) n++;
  }
  return n;
}

int stremio_addon_any_cat_enabled(int addonIdx) {
  stremio_init();
  const StremioAddon *a = stremio_addon_get(addonIdx);
  if (!a) return 0;
  for (int i = 0; i < g_nCats; i++) {
    if (strcmp(g_cats[i].baseUrl, a->baseUrl) == 0 && g_cats[i].enabled) return 1;
  }
  return 0;
}

void stremio_addon_toggle_all_cats(int addonIdx) {
  stremio_init();
  const StremioAddon *a = stremio_addon_get(addonIdx);
  if (!a) return;
  int target = stremio_addon_any_cat_enabled(addonIdx) ? 0 : 1;
  for (int i = 0; i < g_nCats; i++) {
    if (strcmp(g_cats[i].baseUrl, a->baseUrl) == 0) {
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
