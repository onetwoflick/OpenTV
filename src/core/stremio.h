#ifndef OTV_STREMIO_H
#define OTV_STREMIO_H

#include <stddef.h>
#include "core/xtream.h"

#define STREMIO_API_BASE    "https://api.strem.io"
#define STREMIO_MAX_ADDONS  24
#define STREMIO_MAX_CATS    24
#define STREMIO_MAX_TYPES   6
#define STREMIO_MAX_PFX     6

typedef struct {
  char id[64];
  char type[24];       /* "movie", "series", "tv", "channel", ... */
  char name[96];
  char baseUrl[384];   /* addon transportUrl without /manifest.json */
  char query[192];     /* optional query string e.g. ?token=... */
  char addonName[64];
  int  hasSearch;
  int  hasSkip;
  int  enabled;
} StremioCatalog;

typedef struct {
  char id[96];
  char name[64];
  char baseUrl[384];
  char query[192];
  char types[STREMIO_MAX_TYPES][24];
  int  ntypes;
  char idPrefixes[STREMIO_MAX_PFX][24];
  int  nprefixes;
  int  hasStream;
  int  hasCatalog;
  int  hasMeta;
  int  hasSubtitles;
} StremioAddon;

typedef void (*StremioAuthCb)(int ok, const char *err, void *ud);
typedef void (*StremioSyncCb)(int ok, const char *err, int nAddons, int nStream, int nCatalog, void *ud);
typedef void (*StremioSubsCb)(int ok, const char *err, const OtvSubtitle *subs, int count, void *ud);

/* Initialization & auth state */
void stremio_init(void);
int  stremio_has_auth(void);
int  stremio_auth_expired(void);
void stremio_set_auth_expired(int expired);
const char *stremio_email(void);
const char *stremio_auth_key(void);
const char *stremio_status_msg(void);
void stremio_set_auth_key(const char *key);
void stremio_logout(void);

/* Async API calls (callbacks run on main thread via net_pump) */
void stremio_login(const char *email, const char *password, StremioAuthCb cb, void *ud);
void stremio_sync_addons(StremioSyncCb cb, void *ud);
void stremio_fetch_subtitles(const char *type, const char *id, int season, int episode,
                             StremioSubsCb cb, void *ud);
void stremio_cancel_subtitles(void);

/* Synced addon & catalog inspection */
int  stremio_addon_count(void);
const StremioAddon *stremio_addon_get(int idx);
int  stremio_stream_addon_count(void);
int  stremio_subtitle_addon_count(void);
int  stremio_catalog_count(void);
int  stremio_enabled_catalog_count(void);
const StremioCatalog *stremio_catalog_get(int idx);
void stremio_catalog_toggle(int idx);
int  stremio_addon_cat_count(int addonIdx);
int  stremio_addon_any_cat_enabled(int addonIdx);
void stremio_addon_toggle_all_cats(int addonIdx);

/* URL helper: builds "<baseUrl><path><query>" safely */
void stremio_build_url(const char *baseUrl, const char *query, const char *path, char *out, size_t cap);

/* Match check for stream & subtitle lookup */
int  stremio_addon_matches(const StremioAddon *a, const char *type, const char *id);
int  stremio_addon_matches_subtitles(const StremioAddon *a, const char *type, const char *id);

/* /meta/ LRU cache honoring cacheMaxAge & invalidated on addon manifest changes */
const char *stremio_meta_cache_get(const char *key);
void        stremio_meta_cache_put(const char *key, const char *json, int cacheMaxAgeSec);

#endif
