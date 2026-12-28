#ifndef OTV_XTREAM_H
#define OTV_XTREAM_H

#include <stddef.h>
#include <stdint.h>

#define OTV_URL_MAX          1536
#define OTV_PROXY_HEADER_MAX 8
#define OTV_SUB_MAX          16

typedef struct {
  char key[64];
  char val[256];
} OtvProxyHeader;

typedef struct {
  char id[64];
  char url[OTV_URL_MAX];
  char lang[16];
  char label[64];
} OtvSubtitle;

typedef struct {
  OtvSubtitle items[OTV_SUB_MAX];
  int         count;
} OtvSubtitleList;

typedef struct {
  OtvProxyHeader proxyHeaders[OTV_PROXY_HEADER_MAX];
  int            nProxyHeaders;
  int64_t        videoSize;
  char           filename[256];
  int            notWebReady;
  char           bingeGroup[128];
} OtvBehaviorHints;

typedef struct {
  OtvBehaviorHints hints;
  OtvSubtitleList  subs;
  int              isLive;
} OtvPlaybackParams;

typedef struct {
  char serverUrl[256];
  char username[128];
  char password[128];
  char status[32];
  char expiry[32];
  int activeCons;
  int maxCons;
  int configured;
} OtvConfig;

typedef struct {
  char url[OTV_URL_MAX];
  char quality[48];
  char feed[48];
} OtvStream;

typedef struct {
  char title[256];
  char rawTitle[256];
  char category[128];
  char logo[512];
  char streamUrl[OTV_URL_MAX];
  char tvgId[128];
  char baseId[128];
  char country[8];
  char rating[16];
  char plot[1024];
  char releaseDate[32];
  char ext[16];
  long streamId;
  long seriesId;
  long long addedTs;
  int isXtream;
  int isVod;
  int isSeries;
  OtvStream streams[6];
  int nstreams;
  int activeStreamIdx;
} OtvItem;

typedef struct {
  OtvItem *items;
  int count;
  int cap;
} OtvItemList;

typedef struct {
  char id[32];
  int season;
  int epNum;
  char title[256];
  char duration[32];
  char ext[16];
  char thumb[512];
  char streamUrl[OTV_URL_MAX];
} OtvEpisode;

typedef struct {
  int seasonNum;
  OtvEpisode *eps;
  int count;
} OtvSeason;

typedef struct {
  char title[256];
  char plot[1024];
  char backdrop[512];
  OtvSeason *seasons;
  int nseasons;
} OtvSeriesInfo;

/* Config persistence */
void xtream_load_config(OtvConfig *out);
void xtream_save_config(const OtvConfig *cfg);
void xtream_clear_config(void);

/* Title & Category Hygiene */
void xtream_clean_title(const char *raw, char *out, size_t cap);
int  xtream_is_dummy_header(const char *name);
int  xtream_is_gold_tv(const char *name);

/* Free helpers */
void otv_itemlist_free(OtvItemList *list);
void otv_series_info_free(OtvSeriesInfo *info);

/* Async API Calls (callbacks run on main thread via net_pump) */
typedef void (*XtreamAuthCb)(int ok, const char *err, const OtvConfig *profile, void *ud);
typedef void (*XtreamListCb)(int ok, const char *err, OtvItemList *list, void *ud);
typedef void (*XtreamSeriesInfoCb)(int ok, const char *err, OtvSeriesInfo *info, void *ud);

void xtream_authenticate(const OtvConfig *cfg, XtreamAuthCb cb, void *ud);
void xtream_fetch_live(const char *section, XtreamListCb cb, void *ud);
void xtream_fetch_vod(const char *section, XtreamListCb cb, void *ud);
void xtream_fetch_series(const char *section, XtreamListCb cb, void *ud);
void xtream_fetch_series_info(long seriesId, XtreamSeriesInfoCb cb, void *ud);

/* Lightweight per-tab search index (supports 150,000 items per tab: 0=Live, 1=VOD, 2=Series) */
typedef struct {
  char title[128];
  char normTitle[128];
  char category[64];
  char logo[256];
  char streamUrl[256];
  char releaseDate[16];
  long streamId;
  long seriesId;
  unsigned char isVod;
  unsigned char isSeries;
} OtvSearchItem;

typedef void (*XtreamSearchIndexCb)(OtvSearchItem *items, int count, void *ud);
void xtream_fetch_tab_search(int kind, XtreamSearchIndexCb cb, void *ud);
void xtream_fetch_all_search(XtreamSearchIndexCb cb, void *ud);
void xtream_norm_match_title(const char *raw, char *out, size_t cap);

#endif
