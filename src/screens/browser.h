#ifndef OTV_BROWSER_H
#define OTV_BROWSER_H

#include "core/xtream.h"

typedef enum {
  BROWSE_XTREAM_LIVE = 0,
  BROWSE_XTREAM_VOD,
  BROWSE_XTREAM_SERIES,
  BROWSE_FREE_M3U,
  BROWSE_CATALOG,
  BROWSE_STATIC_LIST
} BrowseSourceKind;

typedef struct {
  BrowseSourceKind kind;
  char section[64];
  char title[128];
  int feedIndex;
} BrowseParams;

void browser_register(void);
void browser_open(const BrowseParams *p);

/* Global search pool accessor (returns all currently cached items across browsed sections) */
int browser_search_pool(const OtvItem **outPtrs, int max);
void browser_preload_search_pool(void);

#endif
