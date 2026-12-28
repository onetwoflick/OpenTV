#ifndef OTV_CATALOG_H
#define OTV_CATALOG_H

#include "core/xtream.h"

/* IPTV-independent catalog fetcher supporting:
   - "trending"    TMDB trending movie/tv
   - "pop_movies"  TMDB popular movies
   - "pop_series"  TMDB popular TV series
   - "top_movies"  TMDB top rated movies
   - "ml_new"      TMDB New Malayalam Movies (Digital/OTT: with_release_type=4, lte today)
   - "ml_pop"      TMDB Popular Malayalam Movies (with_original_language=ml)
   - "stremio:<idx>" Synced Stremio catalog addon row (supports optional skip & search)
*/

typedef void (*CatalogListCb)(int ok, const char *err, OtvItemList *list, void *ud);

void catalog_fetch(const char *section, int skip, const char *searchQuery, CatalogListCb cb, void *ud);
void catalog_search_multi(const char *query, int page, CatalogListCb cb, void *ud);
int  catalog_search_stremio(const char *query, CatalogListCb cb, void *ud);
void catalog_fetch_meta(const char *baseUrl, const char *query, const char *type, const char *id,
                        void (*cb)(int ok, const char *title, const char *plot, const char *poster, const char *bg, void *ud),
                        void *ud);

/* Returns 1 if an OtvItem came from TMDB/Cinemeta/Stremio catalog (IPTV-independent) */
int  catalog_is_item(const OtvItem *it);
/* Extracts Stremio/IMDb ID and type from a catalog item */
void catalog_item_id(const OtvItem *it, char *typeOut, size_t tCap, char *idOut, size_t iCap);

#endif
