#ifndef OTV_M3U_H
#define OTV_M3U_H

#include "core/xtream.h"

typedef struct {
  const char *id;
  const char *name;
  const char *script;
  const char *en;
  const char *url;
  unsigned int c1, c2;
  int usSportsFilter;
} FreeFeedDef;

int m3u_feed_count(void);
const FreeFeedDef *m3u_feed_get(int idx);

/* Fetch & parse a Free Web M3U playlist asynchronously */
void m3u_fetch_feed(const FreeFeedDef *feed, XtreamListCb cb, void *ud);

/* Fetch iptv-org streams.json lazily in background to enrich Free Web channels with backup streams */
void m3u_enrich_streams_async(OtvItemList *list, void (*doneCb)(void *ud), void *ud);

#endif
