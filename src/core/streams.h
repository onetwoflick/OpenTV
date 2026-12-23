#ifndef OTV_STREAMS_H
#define OTV_STREAMS_H

#define STREAMS_MAX 48

typedef struct {
  char url[1024];
  char addonName[48];
  char title[192];
  char resBadge[16];    /* "4K", "1080p", "720p", "SD", "" */
  char hdrBadge[16];    /* "DV", "HDR10+", "HDR", "" */
  char codecBadge[16];  /* "HEVC", "AV1", "H264", "" */
  char audioBadge[24];  /* "ATMOS", "EAC3", "DTS", "AAC", "" */
  char sizeLabel[24];   /* "12.4 GB", "" */
  int  isLive;
  int  score;           /* ranking score (higher = better) */
} StreamCandidate;

typedef void (*StreamsDoneCb)(const StreamCandidate *items, int count, int pending, void *ud);

/* Queries all matching enabled synced Stremio stream addons concurrently.
   Filters strictly to direct HTTPS URLs (MP4/MKV for VOD, .m3u8/.ts for Live).
   Callback is invoked progressively as addons respond and finally when pending == 0. */
void streams_fetch(const char *type, const char *id, int season, int episode,
                   StreamsDoneCb cb, void *ud);

/* Resolves a TMDB movie ID -> IMDb ID ("tt...") before calling streams_fetch(). */
void streams_fetch_tmdb_movie(int tmdbId, StreamsDoneCb cb, void *ud);
void streams_fetch_tmdb_series(int tmdbId, int season, int episode, StreamsDoneCb cb, void *ud);

/* Cancels any in-flight lookup generation safely */
void streams_cancel(void);

#endif
