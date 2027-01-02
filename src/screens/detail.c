#include "core/app.h"
#include "core/catalog.h"
#include "core/cw.h"
#include "core/ep_watched.h"
#include "core/keys.h"
#include "core/net.h"
#include "core/streams.h"
#include "core/stremio.h"
#include "core/tmdb.h"
#include "core/video.h"
#include "core/xtream.h"
#include "cJSON.h"
#include "platform/plat.h"
#include "screens/browser.h"
#include "screens/player.h"
#include "ui/gfx.h"
#include "ui/glass.h"
#include "ui/img.h"
#include "ui/text.h"
#include "ui/sound.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FOCUS_CYAN RGB(0, 229, 255)
#define CANVAS_BG  RGB(11, 14, 22)
#define EP_ROW_H   104.0f
#define EP_CARD_H  90.0f
#define EP_VIEW_Y  520.0f
#define EP_VIEW_H  524.0f

extern const char *streams_last_notice(void);

static void draw_focus_frame(float x, float y, float w, float h, float r) {
  gfx_ring_out(x - 3.0f, y - 3.0f, w + 6.0f, h + 6.0f, r + 3.0f, 5.0f, RGBA(0, 229, 255, 72));
  gfx_ring_out(x, y, w, h, r, 3.5f, FOCUS_CYAN);
  gfx_ring(x, y, w, h, r, 1.5f, RGBA(255, 255, 255, 235));
}

static void draw_placeholder_label(const char *title, float x, float y, float w, float h, float r) {
  gfx_rrect(x, y, w, h, r, RGB(18, 23, 36));
  char mono[4] = "?";
  if (title && *title) {
    mono[0] = title[0];
    mono[1] = 0;
  }
  text_draw(mono, x + w * 0.5f, y + h * 0.5f - 28.0f, 56, 800, RGBA(100, 116, 139, 110), 0, 0, ALIGN_CENTER);
}

static OtvItem curItem;
static TmdbMovieDetails tmdbDet;
static int hasTmdb = 0;
static int loadingTmdb = 0;

/* Synced Stremio Stream Picker modal state */
static int spOpen = 0;
static int spLoading = 0;
static int spPending = 0;
static int spIdx = 0;
static int spScroll = 0;
static int spSeason = 0;
static int spEpisode = 0;
static int spUserMoved = 0;
static unsigned spGen = 0;
static char spEpTitle[192];
static char lastBingeGroup[128];
static char lastBingeItemKey[192];
static StreamCandidate spList[STREAMS_MAX];
static int spCount = 0;
static OtvSubtitle spAddonSubs[OTV_SUB_MAX];
static int spAddonSubsCount = 0;

/* Catalog series state (TMDB TV & Stremio series meta) */
static int  seriesIsCatalog = 0;
static int  seriesTmdbId = 0;
static char seriesImdbId[32];
static int  seriesSeasonLoaded[64];
static int  seriesSeasonLoading[64];

static void sanitize_tsv_field(const char *src, char *dst, size_t cap) {
  if (!dst || cap == 0) return;
  size_t j = 0;
  if (src) {
    for (size_t i = 0; src[i] && j + 1 < cap; i++) {
      char c = src[i];
      if (c == '\t' || c == '\r' || c == '\n') c = ' ';
      dst[j++] = c;
    }
  }
  dst[j] = 0;
}

static void sanitize_hdr_field(const char *src, char *dst, size_t cap) {
  if (!dst || cap == 0) return;
  size_t j = 0;
  if (src) {
    for (size_t i = 0; src[i] && j + 1 < cap; i++) {
      char c = src[i];
      if (c == '\r' || c == '\n') continue;
      dst[j++] = c;
    }
  }
  dst[j] = 0;
}

static int append_sub_line(char *buf, size_t cap, size_t *pos, const OtvSubtitle *sub,
                           const char **seenUrls, int *seenCount, int seenMax) {
  if (!sub || !sub->url[0] || !buf || !pos || *pos >= cap) return 0;
  for (int i = 0; i < *seenCount; i++) {
    if (seenUrls[i] && strcmp(seenUrls[i], sub->url) == 0) return 0;
  }
  char id[64], url[OTV_URL_MAX], lang[16], label[64];
  sanitize_tsv_field(sub->id, id, sizeof id);
  sanitize_tsv_field(sub->url, url, sizeof url);
  sanitize_tsv_field(sub->lang, lang, sizeof lang);
  sanitize_tsv_field(sub->label, label, sizeof label);
  if (!url[0]) return 0;
  int n = snprintf(buf + *pos, cap - *pos, "%s\t%s\t%s\t%s\n", id, url, lang, label);
  if (n <= 0 || (size_t)n >= cap - *pos) return 0;
  *pos += (size_t)n;
  if (*seenCount < seenMax) seenUrls[(*seenCount)++] = sub->url;
  return 1;
}

static void apply_stream_launch_params(const StreamCandidate *sc) {
  static char hdrBuf[OTV_PROXY_HEADER_MAX * 336];
  hdrBuf[0] = 0;
  if (sc && sc->nProxyHeaders > 0) {
    size_t pos = 0;
    int lim = sc->nProxyHeaders < OTV_PROXY_HEADER_MAX ? sc->nProxyHeaders : OTV_PROXY_HEADER_MAX;
    for (int i = 0; i < lim; i++) {
      char k[64], v[256];
      sanitize_hdr_field(sc->proxyHeaders[i].key, k, sizeof k);
      sanitize_hdr_field(sc->proxyHeaders[i].val, v, sizeof v);
      if (!k[0] || !v[0]) continue;
      int n = snprintf(hdrBuf + pos, sizeof hdrBuf - pos, "%s: %s\n", k, v);
      if (n <= 0 || (size_t)n >= sizeof hdrBuf - pos) break;
      pos += (size_t)n;
    }
  }
  video_set_proxy_headers(hdrBuf);

  static char subsBuf[OTV_SUB_MAX * (OTV_URL_MAX + 160)];
  subsBuf[0] = 0;
  const char *seenUrls[OTV_SUB_MAX * 2];
  int seenCount = 0;
  size_t pos = 0;
  if (sc && sc->nsubs > 0) {
    int lim = sc->nsubs < OTV_SUB_MAX ? sc->nsubs : OTV_SUB_MAX;
    for (int i = 0; i < lim; i++) {
      append_sub_line(subsBuf, sizeof subsBuf, &pos, &sc->subs[i], seenUrls, &seenCount, OTV_SUB_MAX * 2);
    }
  }
  for (int i = 0; i < spAddonSubsCount; i++) {
    append_sub_line(subsBuf, sizeof subsBuf, &pos, &spAddonSubs[i], seenUrls, &seenCount, OTV_SUB_MAX * 2);
  }
  video_set_ext_subs(subsBuf);
}

static void on_addon_subs(int ok, const char *err, const OtvSubtitle *subs, int count, void *ud) {
  (void)err;
  if ((unsigned)(uintptr_t)ud != spGen) return;
  if (!ok || !subs || count <= 0) return;
  int lim = count < OTV_SUB_MAX ? count : OTV_SUB_MAX;
  for (int i = 0; i < lim; i++) {
    spAddonSubs[i] = subs[i];
  }
  spAddonSubsCount = lim;
}

static void on_streams_update(const StreamCandidate *items, int count, int pending, void *ud) {
  (void)ud;
  spCount = count < STREAMS_MAX ? count : STREAMS_MAX;
  for (int i = 0; i < spCount; i++) spList[i] = items[i];
  spPending = pending;
  spLoading = (pending > 0);
  if (!spUserMoved && lastBingeGroup[0] && spCount > 0) {
    for (int i = 0; i < spCount; i++) {
      if (spList[i].bingeGroup[0] && strcmp(spList[i].bingeGroup, lastBingeGroup) == 0) {
        spIdx = i;
        if (spIdx < spScroll) spScroll = spIdx;
        else if (spIdx >= spScroll + 6) spScroll = spIdx - 5;
        return;
      }
    }
  }
  if (spIdx >= spCount) spIdx = spCount > 0 ? spCount - 1 : 0;
}

static void open_stream_picker_for(int season, int episode, const char *epTitle) {
  if (stremio_stream_addon_count() <= 0) {
    toast("Sign in & sync Stremio addons in Settings > Account & Sync", 2800, "STREMIO");
    return;
  }
  spGen++;
  spOpen = 1;
  spLoading = 1;
  spPending = 1;
  spIdx = 0;
  spScroll = 0;
  spUserMoved = 0;
  spCount = 0;
  spAddonSubsCount = 0;
  spSeason = season;
  spEpisode = episode;
  snprintf(spEpTitle, sizeof spEpTitle, "%s", epTitle ? epTitle : "");

  if (catalog_is_item(&curItem)) {
    char ctype[24], cid[128];
    catalog_item_id(&curItem, ctype, sizeof ctype, cid, sizeof cid);
    if (curItem.isSeries) {
      int s = season > 0 ? season : 1;
      int e = episode > 0 ? episode : 1;
      if (seriesImdbId[0]) {
        if (stremio_subtitle_addon_count() > 0)
          stremio_fetch_subtitles("series", seriesImdbId, s, e, on_addon_subs, (void *)(uintptr_t)spGen);
        streams_fetch("series", seriesImdbId, s, e, on_streams_update, NULL);
        return;
      }
      if (strncmp(curItem.tvgId, "tmdb:", 5) == 0) {
        streams_fetch_tmdb_series(atoi(cid), s, e, on_streams_update, NULL);
        return;
      }
      if (stremio_subtitle_addon_count() > 0)
        stremio_fetch_subtitles("series", cid, s, e, on_addon_subs, (void *)(uintptr_t)spGen);
      streams_fetch("series", cid, s, e, on_streams_update, NULL);
      return;
    }
    if (strncmp(curItem.tvgId, "tmdb:", 5) == 0) {
      streams_fetch_tmdb_movie(atoi(cid), on_streams_update, NULL);
      return;
    }
    const char *mt = ctype[0] ? ctype : "movie";
    if (stremio_subtitle_addon_count() > 0)
      stremio_fetch_subtitles(mt, cid, 0, 0, on_addon_subs, (void *)(uintptr_t)spGen);
    streams_fetch(mt, cid, 0, 0, on_streams_update, NULL);
    return;
  }
  /* Fallback: if TMDB returned an imdbId for an IPTV movie/series */
  if (hasTmdb && tmdbDet.imdbId[0]) {
    if (curItem.isSeries) {
      int s = season > 0 ? season : 1;
      int e = episode > 0 ? episode : 1;
      if (stremio_subtitle_addon_count() > 0)
        stremio_fetch_subtitles("series", tmdbDet.imdbId, s, e, on_addon_subs, (void *)(uintptr_t)spGen);
      streams_fetch("series", tmdbDet.imdbId, s, e, on_streams_update, NULL);
    } else {
      if (stremio_subtitle_addon_count() > 0)
        stremio_fetch_subtitles("movie", tmdbDet.imdbId, 0, 0, on_addon_subs, (void *)(uintptr_t)spGen);
      streams_fetch("movie", tmdbDet.imdbId, 0, 0, on_streams_update, NULL);
    }
    return;
  }
  spLoading = 0;
  spPending = 0;
  toast("No IMDb / catalog ID found for stream lookup", 2400, "STREAMS");
}

static void open_stream_picker(void) {
  open_stream_picker_for(0, 0, NULL);
}

static void draw_stream_picker(void) {
  gfx_rect(0.0f, 0.0f, SB_W, SB_H, RGBA(4, 7, 13, 210));
  float mw = 960.0f, mh = 680.0f;
  float mx = (SB_W - mw) * 0.5f;
  float my = (SB_H - mh) * 0.5f;
  gfx_rrect(mx, my, mw, mh, 24.0f, RGB(15, 20, 32));
  gfx_ring(mx, my, mw, mh, 24.0f, 1.5f, RGBA(148, 163, 184, 65));

  text_draw("Select Stream", mx + 36.0f, my + 28.0f, 30, 800, RGB(255, 255, 255), 0, 0, ALIGN_LEFT);
  char sub[96];
  if (spLoading) snprintf(sub, sizeof sub, "Querying synced addons... (%d found)", spCount);
  else snprintf(sub, sizeof sub, "%d direct HTTPS stream%s", spCount, spCount == 1 ? "" : "s");
  text_draw(sub, mx + mw - 36.0f, my + 38.0f, 17, 600, FOCUS_CYAN, 0, 0, ALIGN_RIGHT);
  char itemSub[384];
  if (spSeason > 0 && spEpisode > 0) {
    if (spEpTitle[0]) snprintf(itemSub, sizeof itemSub, "%s  ·  S%02dE%02d — %s", curItem.title, spSeason, spEpisode, spEpTitle);
    else snprintf(itemSub, sizeof itemSub, "%s  ·  S%02dE%02d", curItem.title, spSeason, spEpisode);
  } else {
    snprintf(itemSub, sizeof itemSub, "%s", curItem.title);
  }
  text_draw(itemSub, mx + 36.0f, my + 68.0f, 18, 500, RGBA(148, 163, 184, 220), 0, mw - 72.0f, ALIGN_LEFT);
  gfx_rect(mx + 36.0f, my + 104.0f, mw - 72.0f, 1.0f, RGBA(148, 163, 184, 42));

  if (spCount == 0) {
    const char *notice = streams_last_notice();
    const char *msg = spLoading ? "Searching your Stremio stream addons..."
                    : (notice && notice[0]) ? notice
                    : "No direct HTTPS streams returned. Check Settings > Account & Sync.";
    text_draw_wrapped(msg, mx + mw * 0.5f, my + mh * 0.5f - 24.0f, mw - 140.0f, 3,
                      20, 600, (notice && notice[0] && !spLoading) ? RGB(251, 191, 36) : RGBA(203, 213, 225, 210),
                      0, ALIGN_CENTER, 30.0f);
  } else {
    int vis = 6;
    float ry0 = my + 124.0f, rh = 72.0f, rg = 10.0f;
    for (int v = 0; v < vis; v++) {
      int idx = spScroll + v;
      if (idx >= spCount) break;
      const StreamCandidate *sc = &spList[idx];
      float ry = ry0 + v * (rh + rg);
      int foc = (idx == spIdx);
      gfx_rrect(mx + 32.0f, ry, mw - 64.0f, rh, 14.0f, foc ? RGBA(14, 38, 54, 248) : RGBA(24, 31, 48, 210));
      if (foc) draw_focus_frame(mx + 32.0f, ry, mw - 64.0f, rh, 14.0f);
      else gfx_ring(mx + 32.0f, ry, mw - 64.0f, rh, 14.0f, 1.0f, RGBA(148, 163, 184, 36));

      /* Left badges */
      float bx = mx + 52.0f;
      if (sc->resBadge[0]) {
        uint32_t rc = !strcmp(sc->resBadge, "4K") ? FOCUS_CYAN : RGB(226, 232, 240);
        float bw = text_width(sc->resBadge, 14, 800, 0) + 18.0f;
        gfx_rrect(bx, ry + 12.0f, bw, 24.0f, 6.0f, RGBA(0, 0, 0, 140));
        gfx_ring(bx, ry + 12.0f, bw, 24.0f, 6.0f, 1.0f, rc);
        text_draw(sc->resBadge, bx + bw * 0.5f, ry + 16.0f, 14, 800, rc, 0, 0, ALIGN_CENTER);
        bx += bw + 8.0f;
      }
      if (sc->hdrBadge[0]) {
        uint32_t hc = !strcmp(sc->hdrBadge, "DV") ? RGB(245, 197, 24) : RGB(52, 211, 153);
        float bw = text_width(sc->hdrBadge, 13, 800, 0) + 16.0f;
        gfx_rrect(bx, ry + 12.0f, bw, 24.0f, 6.0f, RGBA(0, 0, 0, 140));
        gfx_ring(bx, ry + 12.0f, bw, 24.0f, 6.0f, 1.0f, hc);
        text_draw(sc->hdrBadge, bx + bw * 0.5f, ry + 16.0f, 13, 800, hc, 0, 0, ALIGN_CENTER);
        bx += bw + 8.0f;
      }
      if (sc->codecBadge[0]) {
        float bw = text_width(sc->codecBadge, 13, 700, 0) + 14.0f;
        gfx_rrect(bx, ry + 12.0f, bw, 24.0f, 6.0f, RGBA(255, 255, 255, 22));
        text_draw(sc->codecBadge, bx + bw * 0.5f, ry + 16.0f, 13, 700, RGB(203, 213, 225), 0, 0, ALIGN_CENTER);
        bx += bw + 8.0f;
      }
      if (sc->audioBadge[0]) {
        float bw = text_width(sc->audioBadge, 13, 700, 0) + 14.0f;
        gfx_rrect(bx, ry + 12.0f, bw, 24.0f, 6.0f, RGBA(255, 255, 255, 22));
        text_draw(sc->audioBadge, bx + bw * 0.5f, ry + 16.0f, 13, 700, RGB(203, 213, 225), 0, 0, ALIGN_CENTER);
        bx += bw + 8.0f;
      }
      char rightInfo[96];
      if (sc->sizeLabel[0]) snprintf(rightInfo, sizeof rightInfo, "%s  ·  %s", sc->sizeLabel, sc->addonName);
      else snprintf(rightInfo, sizeof rightInfo, "%s", sc->addonName);
      text_draw(rightInfo, mx + mw - 52.0f, ry + 16.0f, 15, 700, RGB(226, 232, 240), 0, 260.0f, ALIGN_RIGHT);
      text_draw(sc->title, mx + 52.0f, ry + 42.0f, 15, 500, RGBA(148, 163, 184, 225), 0, mw - 104.0f, ALIGN_LEFT);
    }
  }
  text_draw("Up/Down Move   •   OK Play Direct HTTPS   •   Back Close", mx + mw * 0.5f, my + mh - 36.0f, 15, 600, RGBA(148, 163, 184, 200), 0, 0, ALIGN_CENTER);
}

static OtvSeriesInfo serInfo;
static int hasSerInfo = 0;
static unsigned detailGen = 0;
static int loadingSeries = 0;
static int seasonIdx = 0;
static int seasonBtnFoc = 0;
static int epIdx = 0;
static float epScrollY = 0.0f;
static float epTargetScrollY = 0.0f;

static int focusRow = 0; /* Movie: 0 = Buttons, 1 = Cast | Series: 0 = Seasons, 1 = Episodes */
static int epCol = 0; /* Series ep row: 0 = Play Episode, 1 = Toggle Watched */
static int btnIdx = 0;
static int castIdx = 0;

static int cmp_season_num(const void *a, const void *b) {
  const OtvSeason *sa = (const OtvSeason *)a;
  const OtvSeason *sb = (const OtvSeason *)b;
  /* Put Season 0 (Specials) after regular seasons */
  int ka = (sa->seasonNum == 0) ? 9999 : sa->seasonNum;
  int kb = (sb->seasonNum == 0) ? 9999 : sb->seasonNum;
  return ka - kb;
}

static int cmp_ep_num(const void *a, const void *b) {
  const OtvEpisode *ea = (const OtvEpisode *)a;
  const OtvEpisode *eb = (const OtvEpisode *)b;
  return ea->epNum - eb->epNum;
}

static OtvSeason *series_ensure_season(OtvSeriesInfo *info, int seasonNum) {
  for (int i = 0; i < info->nseasons; i++) {
    if (info->seasons[i].seasonNum == seasonNum) return &info->seasons[i];
  }
  OtvSeason *ns = realloc(info->seasons, (size_t)(info->nseasons + 1) * sizeof(OtvSeason));
  if (!ns) return NULL;
  info->seasons = ns;
  OtvSeason *sn = &info->seasons[info->nseasons++];
  memset(sn, 0, sizeof *sn);
  sn->seasonNum = seasonNum;
  return sn;
}

static void series_add_ep(OtvSeason *sn, int seasonNum, int epNum, const char *id,
                          const char *title, const char *duration, const char *thumb,
                          const char *streamKey) {
  if (!sn) return;
  OtvEpisode *ne = realloc(sn->eps, (size_t)(sn->count + 1) * sizeof(OtvEpisode));
  if (!ne) return;
  sn->eps = ne;
  OtvEpisode *ep = &sn->eps[sn->count++];
  memset(ep, 0, sizeof *ep);
  ep->season = seasonNum;
  ep->epNum = epNum;
  if (id && *id) snprintf(ep->id, sizeof ep->id, "%s", id);
  if (title && *title) snprintf(ep->title, sizeof ep->title, "%s", title);
  else snprintf(ep->title, sizeof ep->title, "Episode %d", epNum);
  if (duration && *duration) snprintf(ep->duration, sizeof ep->duration, "%s", duration);
  if (thumb && *thumb) snprintf(ep->thumb, sizeof ep->thumb, "%s", thumb);
  if (streamKey && *streamKey) snprintf(ep->streamUrl, sizeof ep->streamUrl, "%s", streamKey);
}

static void series_sort_all(OtvSeriesInfo *info) {
  if (!info || info->nseasons <= 0) return;
  qsort(info->seasons, (size_t)info->nseasons, sizeof(OtvSeason), cmp_season_num);
  for (int i = 0; i < info->nseasons; i++) {
    if (info->seasons[i].count > 1) {
      qsort(info->seasons[i].eps, (size_t)info->seasons[i].count, sizeof(OtvEpisode), cmp_ep_num);
    }
  }
}

static void series_focus_first_unwatched(void) {
  seasonIdx = 0;
  seasonBtnFoc = 0;
  epIdx = 0;
  epCol = 0;
  epScrollY = 0.0f;
  epTargetScrollY = 0.0f;
  for (int s = 0; s < serInfo.nseasons; s++) {
    const OtvSeason *sn = &serInfo.seasons[s];
    int found = 0;
    for (int e = 0; e < sn->count; e++) {
      if (!ep_is_watched(sn->eps[e].streamUrl)) {
        seasonIdx = s;
        epIdx = e;
        found = 1;
        break;
      }
    }
    if (found) break;
  }
  float y = epIdx * EP_ROW_H, viewH = EP_VIEW_H;
  if (y - epTargetScrollY > viewH - EP_ROW_H) epTargetScrollY = y - (viewH - EP_ROW_H);
  if (epTargetScrollY < 0.0f) epTargetScrollY = 0.0f;
  epScrollY = epTargetScrollY;
}

static void on_tmdb_loaded(const TmdbMovieDetails *det, void *ud) {
  if ((unsigned)(uintptr_t)ud != detailGen) return;
  loadingTmdb = 0;
  if (det && det->id > 0) {
    char keptImdb[32];
    snprintf(keptImdb, sizeof keptImdb, "%s", seriesImdbId);
    tmdbDet = *det;
    hasTmdb = 1;
    if (!tmdbDet.imdbId[0] && keptImdb[0]) snprintf(tmdbDet.imdbId, sizeof tmdbDet.imdbId, "%s", keptImdb);
    if (!seriesImdbId[0] && tmdbDet.imdbId[0]) snprintf(seriesImdbId, sizeof seriesImdbId, "%s", tmdbDet.imdbId);
  }
}

static void on_series_loaded(int ok, const char *err, OtvSeriesInfo *info, void *ud) {
  (void)err;
  if ((unsigned)(uintptr_t)ud != detailGen) {
    if (info) otv_series_info_free(info);
    return;
  }
  loadingSeries = 0;
  if (hasSerInfo) {
    otv_series_info_free(&serInfo);
    hasSerInfo = 0;
  }
  if (ok && info) {
    serInfo = *info;
    hasSerInfo = 1;
    series_focus_first_unwatched();
  } else if (info) {
    otv_series_info_free(info);
  }
}

/* ---- TMDB TV Series Seasons & Episodes Loader ---- */
typedef struct {
  unsigned gen;
  int      seasonNum;
  int      seasonPos;
} TmdbSeasonCtx;

static void on_tmdb_season_loaded(int st, const unsigned char *body, size_t len, void *ud) {
  (void)len;
  TmdbSeasonCtx *sc = ud;
  unsigned gen = sc->gen;
  int sNum = sc->seasonNum;
  int sPos = sc->seasonPos;
  free(sc);

  if (gen != detailGen) return;
  if (sPos >= 0 && sPos < 64) seriesSeasonLoading[sPos] = 0;
  if (st < 200 || st >= 300 || !body || !hasSerInfo) return;

  OtvSeason *sn = NULL;
  for (int i = 0; i < serInfo.nseasons; i++) {
    if (serInfo.seasons[i].seasonNum == sNum) { sn = &serInfo.seasons[i]; break; }
  }
  if (!sn) return;
  if (sn->eps) { free(sn->eps); sn->eps = NULL; sn->count = 0; }

  cJSON *j = net_json(body);
  const cJSON *eps = j ? cJSON_GetObjectItem(j, "episodes") : NULL;
  if (cJSON_IsArray(eps)) {
    const cJSON *el;
    cJSON_ArrayForEach(el, eps) {
      const cJSON *en = cJSON_GetObjectItem(el, "episode_number");
      int epNum = cJSON_IsNumber(en) ? (int)en->valuedouble : (sn->count + 1);
      const cJSON *nm = cJSON_GetObjectItem(el, "name");
      const cJSON *rt = cJSON_GetObjectItem(el, "runtime");
      const cJSON *sp = cJSON_GetObjectItem(el, "still_path");

      char dur[32] = "";
      if (cJSON_IsNumber(rt) && rt->valuedouble > 0) snprintf(dur, sizeof dur, "%d min", (int)rt->valuedouble);
      char thumb[512] = "";
      if (cJSON_IsString(sp) && sp->valuestring[0] == '/') {
        snprintf(thumb, sizeof thumb, "https://image.tmdb.org/t/p/w300%s", sp->valuestring);
      }
      char skey[160], idBuf[32];
      if (seriesImdbId[0]) {
        snprintf(skey, sizeof skey, "stremio:series:%s:%d:%d", seriesImdbId, sNum, epNum);
        snprintf(idBuf, sizeof idBuf, "%s:%d:%d", seriesImdbId, sNum, epNum);
      } else {
        snprintf(skey, sizeof skey, "stremio:series:tmdb%d:%d:%d", seriesTmdbId, sNum, epNum);
        snprintf(idBuf, sizeof idBuf, "%d:%d", sNum, epNum);
      }
      series_add_ep(sn, sNum, epNum, idBuf, cJSON_IsString(nm) ? nm->valuestring : "", dur, thumb, skey);
    }
    if (sn->count > 1) qsort(sn->eps, (size_t)sn->count, sizeof(OtvEpisode), cmp_ep_num);
  }
  if (j) net_json_free(j);
  if (sPos >= 0 && sPos < 64) seriesSeasonLoaded[sPos] = 1;
  loadingSeries = 0;
  if (seasonIdx == sPos && epIdx >= sn->count) epIdx = 0;
}

static void fetch_tmdb_season(int tmdbId, int sPos, int seasonNum, unsigned gen) {
  const char *key = tmdb_api_key();
  if (!key || !*key || tmdbId <= 0 || sPos < 0 || sPos >= 64) return;
  if (seriesSeasonLoaded[sPos] || seriesSeasonLoading[sPos]) return;
  seriesSeasonLoading[sPos] = 1;
  TmdbSeasonCtx *sc = calloc(1, sizeof *sc);
  sc->gen = gen;
  sc->seasonNum = seasonNum;
  sc->seasonPos = sPos;
  char url[512];
  snprintf(url, sizeof url, "https://api.themoviedb.org/3/tv/%d/season/%d?api_key=%s", tmdbId, seasonNum, key);
  net_get_timeout(url, 12000, on_tmdb_season_loaded, sc);
}

static void on_tmdb_tv_info(int st, const unsigned char *body, size_t len, void *ud) {
  (void)len;
  unsigned gen = (unsigned)(uintptr_t)ud;
  if (gen != detailGen) return;
  if (st < 200 || st >= 300 || !body) {
    loadingSeries = 0;
    return;
  }
  cJSON *j = net_json(body);
  if (!j) { loadingSeries = 0; return; }

  const cJSON *ext = cJSON_GetObjectItem(j, "external_ids");
  const cJSON *eim = ext ? cJSON_GetObjectItem(ext, "imdb_id") : NULL;
  if (cJSON_IsString(eim) && *eim->valuestring) {
    snprintf(seriesImdbId, sizeof seriesImdbId, "%s", eim->valuestring);
    if (hasTmdb && !tmdbDet.imdbId[0]) snprintf(tmdbDet.imdbId, sizeof tmdbDet.imdbId, "%s", eim->valuestring);
  }

  if (hasSerInfo) { otv_series_info_free(&serInfo); hasSerInfo = 0; }
  memset(&serInfo, 0, sizeof serInfo);
  memset(seriesSeasonLoaded, 0, sizeof seriesSeasonLoaded);
  memset(seriesSeasonLoading, 0, sizeof seriesSeasonLoading);

  const cJSON *nm = cJSON_GetObjectItem(j, "name");
  const cJSON *ov = cJSON_GetObjectItem(j, "overview");
  const cJSON *bp = cJSON_GetObjectItem(j, "backdrop_path");
  if (cJSON_IsString(nm)) snprintf(serInfo.title, sizeof serInfo.title, "%s", nm->valuestring);
  if (cJSON_IsString(ov)) snprintf(serInfo.plot, sizeof serInfo.plot, "%s", ov->valuestring);
  if (cJSON_IsString(bp) && bp->valuestring[0] == '/') {
    snprintf(serInfo.backdrop, sizeof serInfo.backdrop, "https://image.tmdb.org/t/p/w1280%s", bp->valuestring);
  }

  const cJSON *seasons = cJSON_GetObjectItem(j, "seasons");
  if (cJSON_IsArray(seasons)) {
    const cJSON *s;
    int hasRegular = 0;
    cJSON_ArrayForEach(s, seasons) {
      const cJSON *sn = cJSON_GetObjectItem(s, "season_number");
      if (cJSON_IsNumber(sn) && (int)sn->valuedouble > 0) hasRegular = 1;
    }
    cJSON_ArrayForEach(s, seasons) {
      if (serInfo.nseasons >= 64) break;
      const cJSON *sn = cJSON_GetObjectItem(s, "season_number");
      const cJSON *ec = cJSON_GetObjectItem(s, "episode_count");
      if (!cJSON_IsNumber(sn)) continue;
      int sNum = (int)sn->valuedouble;
      if (hasRegular && sNum <= 0) continue;
      if (cJSON_IsNumber(ec) && (int)ec->valuedouble <= 0) continue;
      series_ensure_season(&serInfo, sNum);
    }
  }
  net_json_free(j);

  if (serInfo.nseasons > 0) {
    qsort(serInfo.seasons, (size_t)serInfo.nseasons, sizeof(OtvSeason), cmp_season_num);
    hasSerInfo = 1;
    seasonIdx = 0;
    epIdx = 0;
    epCol = 0;
    fetch_tmdb_season(seriesTmdbId, 0, serInfo.seasons[0].seasonNum, gen);
  } else {
    loadingSeries = 0;
  }
}

/* ---- Stremio Series Meta Loader (with cacheMaxAge LRU cache + Cinemeta fallback for tt* IDs) ---- */
typedef struct {
  unsigned gen;
  char     cid[128];
  char     cacheKey[256];
  int      triedCinemeta;
} StremioMetaCtx;

static int parse_stremio_meta_json(cJSON *j, const char *cid) {
  const cJSON *m = j ? cJSON_GetObjectItem(j, "meta") : NULL;
  if (!cJSON_IsObject(m)) return 0;

  OtvSeriesInfo info;
  memset(&info, 0, sizeof info);
  const cJSON *nm = cJSON_GetObjectItem(m, "name");
  const cJSON *ds = cJSON_GetObjectItem(m, "description");
  const cJSON *bg = cJSON_GetObjectItem(m, "background");
  const cJSON *im = cJSON_GetObjectItem(m, "imdb_id");
  if (cJSON_IsString(nm)) snprintf(info.title, sizeof info.title, "%s", nm->valuestring);
  if (cJSON_IsString(ds)) snprintf(info.plot, sizeof info.plot, "%s", ds->valuestring);
  if (cJSON_IsString(bg)) snprintf(info.backdrop, sizeof info.backdrop, "%s", bg->valuestring);
  if (cJSON_IsString(im) && *im->valuestring && !seriesImdbId[0]) {
    snprintf(seriesImdbId, sizeof seriesImdbId, "%s", im->valuestring);
  }

  int parsedEps = 0;
  const cJSON *vids = cJSON_GetObjectItem(m, "videos");
  if (cJSON_IsArray(vids)) {
    const cJSON *v;
    cJSON_ArrayForEach(v, vids) {
      const cJSON *sj = cJSON_GetObjectItem(v, "season");
      const cJSON *ej = cJSON_GetObjectItem(v, "episode");
      if (!ej) ej = cJSON_GetObjectItem(v, "number");
      int sNum = cJSON_IsNumber(sj) ? (int)sj->valuedouble : 1;
      int eNum = cJSON_IsNumber(ej) ? (int)ej->valuedouble : 0;
      if (eNum <= 0) continue;
      const cJSON *vidId = cJSON_GetObjectItem(v, "id");
      const cJSON *vt = cJSON_GetObjectItem(v, "title");
      if (!vt) vt = cJSON_GetObjectItem(v, "name");
      const cJSON *th = cJSON_GetObjectItem(v, "thumbnail");
      char skey[160], idBuf[32];
      snprintf(skey, sizeof skey, "stremio:series:%s:%d:%d", cid, sNum, eNum);
      if (cJSON_IsString(vidId) && *vidId->valuestring) snprintf(idBuf, sizeof idBuf, "%s", vidId->valuestring);
      else snprintf(idBuf, sizeof idBuf, "%s:%d:%d", cid, sNum, eNum);
      OtvSeason *sn = series_ensure_season(&info, sNum);
      series_add_ep(sn, sNum, eNum, idBuf,
                    cJSON_IsString(vt) ? vt->valuestring : "", "",
                    cJSON_IsString(th) ? th->valuestring : "", skey);
      parsedEps++;
    }
  }

  if (parsedEps > 0) {
    series_sort_all(&info);
    if (hasSerInfo) { otv_series_info_free(&serInfo); hasSerInfo = 0; }
    serInfo = info;
    hasSerInfo = 1;
    for (int i = 0; i < serInfo.nseasons && i < 64; i++) seriesSeasonLoaded[i] = 1;
    loadingSeries = 0;
    series_focus_first_unwatched();
    return 1;
  }
  otv_series_info_free(&info);
  return 0;
}

static void on_stremio_meta(int st, const unsigned char *body, size_t len, void *ud) {
  (void)len;
  StremioMetaCtx *mc = ud;
  unsigned gen = mc->gen;
  char cid[128], cacheKey[256];
  snprintf(cid, sizeof cid, "%s", mc->cid);
  snprintf(cacheKey, sizeof cacheKey, "%s", mc->cacheKey);
  int triedCinemeta = mc->triedCinemeta;
  free(mc);

  if (gen != detailGen) return;

  if (st >= 200 && st < 300 && body) {
    cJSON *j = net_json(body);
    if (j) {
      int ok = parse_stremio_meta_json(j, cid);
      if (ok) {
        const cJSON *ttlJ = cJSON_GetObjectItem(j, "cacheMaxAge");
        int ttl = cJSON_IsNumber(ttlJ) ? (int)ttlJ->valuedouble : 0;
        if (cacheKey[0]) stremio_meta_cache_put(cacheKey, (const char *)body, ttl);
        net_json_free(j);
        return;
      }
      net_json_free(j);
    }
  }

  if (!triedCinemeta && strncmp(cid, "tt", 2) == 0) {
    char fbKey[256];
    snprintf(fbKey, sizeof fbKey, "series:cinemeta:%s", cid);
    const char *cached = stremio_meta_cache_get(fbKey);
    if (cached && *cached) {
      cJSON *cj = net_json((const unsigned char *)cached);
      if (cj) {
        int ok = parse_stremio_meta_json(cj, cid);
        net_json_free(cj);
        if (ok) return;
      }
    }
    StremioMetaCtx *fb = calloc(1, sizeof *fb);
    fb->gen = gen;
    snprintf(fb->cid, sizeof fb->cid, "%s", cid);
    snprintf(fb->cacheKey, sizeof fb->cacheKey, "%s", fbKey);
    fb->triedCinemeta = 1;
    char url[512];
    snprintf(url, sizeof url, "https://v3-cinemeta.strem.io/meta/series/%s.json", cid);
    net_get_timeout(url, 12000, on_stremio_meta, fb);
    return;
  }
  loadingSeries = 0;
}

static void fetch_stremio_series_meta(const char *tvgId, const char *cid, unsigned gen) {
  if (!cid || !*cid) { loadingSeries = 0; return; }
  /* tvgId format: "stremio:series:<addonName>" */
  const char *addonName = "";
  if (tvgId && strncmp(tvgId, "stremio:series:", 15) == 0) addonName = tvgId + 15;

  const char *baseUrl = NULL;
  const char *query = NULL;
  if (addonName[0]) {
    int na = stremio_addon_count();
    for (int i = 0; i < na; i++) {
      const StremioAddon *a = stremio_addon_get(i);
      if (a && a->hasMeta && (strcasecmp(a->name, addonName) == 0 || strcasecmp(a->id, addonName) == 0)) {
        baseUrl = a->baseUrl;
        query = a->query;
        break;
      }
    }
    if (!baseUrl) {
      int nc = stremio_catalog_count();
      for (int i = 0; i < nc; i++) {
        const StremioCatalog *sc = stremio_catalog_get(i);
        if (sc && strcasecmp(sc->addonName, addonName) == 0) {
          baseUrl = sc->baseUrl;
          query = sc->query;
          break;
        }
      }
    }
  }

  char cacheKey[256];
  if (baseUrl) {
    snprintf(cacheKey, sizeof cacheKey, "series:%s:%s", addonName[0] ? addonName : "addon", cid);
  } else if (strncmp(cid, "tt", 2) == 0) {
    snprintf(cacheKey, sizeof cacheKey, "series:cinemeta:%s", cid);
  } else {
    loadingSeries = 0;
    return;
  }

  const char *cached = stremio_meta_cache_get(cacheKey);
  if (cached && *cached) {
    cJSON *cj = net_json((const unsigned char *)cached);
    if (cj) {
      int ok = parse_stremio_meta_json(cj, cid);
      net_json_free(cj);
      if (ok) return;
    }
  }

  StremioMetaCtx *mc = calloc(1, sizeof *mc);
  mc->gen = gen;
  snprintf(mc->cid, sizeof mc->cid, "%s", cid);
  snprintf(mc->cacheKey, sizeof mc->cacheKey, "%s", cacheKey);

  char url[2560];
  if (baseUrl) {
    char path[384];
    snprintf(path, sizeof path, "/meta/series/%s.json", cid);
    stremio_build_url(baseUrl, query, path, url, sizeof url);
    mc->triedCinemeta = (strstr(baseUrl, "cinemeta") != NULL);
  } else {
    snprintf(url, sizeof url, "https://v3-cinemeta.strem.io/meta/series/%s.json", cid);
    mc->triedCinemeta = 1;
  }
  net_get_timeout(url, 12000, on_stremio_meta, mc);
}

static void detail_enter(const void *params) {
  detailGen++;
  if (params) curItem = *(const OtvItem *)params;
  {
    char itemKey[192];
    snprintf(itemKey, sizeof itemKey, "%s|%s|%ld", curItem.title, curItem.tvgId, curItem.seriesId);
    if (strcmp(itemKey, lastBingeItemKey) != 0) {
      snprintf(lastBingeItemKey, sizeof lastBingeItemKey, "%s", itemKey);
      lastBingeGroup[0] = 0;
    }
  }
  memset(&tmdbDet, 0, sizeof tmdbDet);
  hasTmdb = 0;
  loadingTmdb = 0;
  if (hasSerInfo) {
    otv_series_info_free(&serInfo);
    hasSerInfo = 0;
  }
  loadingSeries = 0;
  seriesIsCatalog = catalog_is_item(&curItem);
  seriesTmdbId = 0;
  seriesImdbId[0] = 0;
  memset(seriesSeasonLoaded, 0, sizeof seriesSeasonLoaded);
  memset(seriesSeasonLoading, 0, sizeof seriesSeasonLoading);
  spOpen = 0;
  spSeason = 0;
  spEpisode = 0;
  spEpTitle[0] = 0;
  focusRow = 0;
  btnIdx = 0;
  castIdx = 0;
  seasonIdx = 0;
  seasonBtnFoc = 0;
  epIdx = 0;
  epCol = 0;
  epScrollY = 0.0f;
  epTargetScrollY = 0.0f;

  int yr = atoi(curItem.releaseDate);
  const char *lang = (strstr(curItem.category, "MALAYALAM") || strstr(curItem.category, "Malayalam")) ? "ml" : "";
  if (curItem.isSeries) {
    /* Strip episode suffix (" - S01E02") if arriving from Continue Watching so TMDB & title match */
    char *epSep = strstr(curItem.title, " - S");
    if (epSep && epSep > curItem.title) *epSep = 0;

    if (seriesIsCatalog) {
      char ctype[24], cid[128];
      catalog_item_id(&curItem, ctype, sizeof ctype, cid, sizeof cid);
      loadingTmdb = 1;
      if (strncmp(curItem.tvgId, "tmdb:", 5) == 0) {
        seriesTmdbId = atoi(cid);
        const char *key = tmdb_api_key();
        if (key && *key && seriesTmdbId > 0) {
          loadingSeries = 1;
          char url[512];
          snprintf(url, sizeof url, "https://api.themoviedb.org/3/tv/%d?api_key=%s&append_to_response=external_ids",
                   seriesTmdbId, key);
          net_get_timeout(url, 12000, on_tmdb_tv_info, (void *)(uintptr_t)detailGen);
        }
      } else {
        if (strncmp(cid, "tt", 2) == 0) snprintf(seriesImdbId, sizeof seriesImdbId, "%s", cid);
        loadingSeries = 1;
        fetch_stremio_series_meta(curItem.tvgId, cid, detailGen);
      }
      tmdb_fetch_series(curItem.title, yr, lang, on_tmdb_loaded, (void *)(uintptr_t)detailGen);
      return;
    }

    /* Fallback for older CW entries saved before seriesId persistence: resolve via search pool */
    if (curItem.seriesId <= 0) {
      const OtvItem *pool[8192];
      int pn = browser_search_pool(pool, 8192);
      for (int i = 0; i < pn; i++) {
        if (pool[i] && pool[i]->isSeries && pool[i]->seriesId > 0 &&
            strcasecmp(pool[i]->title, curItem.title) == 0) {
          curItem.seriesId = pool[i]->seriesId;
          if (!curItem.logo[0] && pool[i]->logo[0]) snprintf(curItem.logo, sizeof curItem.logo, "%s", pool[i]->logo);
          if (!curItem.category[0] && pool[i]->category[0]) snprintf(curItem.category, sizeof curItem.category, "%s", pool[i]->category);
          break;
        }
      }
    }
    loadingSeries = (curItem.seriesId > 0);
    loadingTmdb = 1;
    if (curItem.seriesId > 0) xtream_fetch_series_info(curItem.seriesId, on_series_loaded, (void *)(uintptr_t)detailGen);
    tmdb_fetch_series(curItem.title, yr, lang, on_tmdb_loaded, (void *)(uintptr_t)detailGen);
  } else {
    loadingTmdb = 1;
    tmdb_fetch_movie(curItem.title, yr, lang, on_tmdb_loaded, (void *)(uintptr_t)detailGen);
  }
}

static void ensure_ep_visible(void) {
  float y = epIdx * EP_ROW_H;
  float viewH = EP_VIEW_H;
  if (y - epTargetScrollY > viewH - EP_ROW_H) epTargetScrollY = y - (viewH - EP_ROW_H);
  if (y - epTargetScrollY < 0.0f) epTargetScrollY = y;
  if (epTargetScrollY < 0.0f) epTargetScrollY = 0.0f;
}

static int detail_key(int k) {
  if (spOpen) {
    if (k == K_BACK) {
      streams_cancel();
      stremio_cancel_subtitles();
      spOpen = 0;
      sound_play(SND_TAB);
      return 1;
    }
    if (k == K_UP && spIdx > 0) {
      spIdx--;
      spUserMoved = 1;
      if (spIdx < spScroll) spScroll = spIdx;
      sound_focus();
      return 1;
    }
    if (k == K_DOWN && spIdx + 1 < spCount) {
      spIdx++;
      spUserMoved = 1;
      if (spIdx >= spScroll + 6) spScroll = spIdx - 5;
      sound_focus();
      return 1;
    }
    if (k == K_OK && spCount > 0 && spIdx < spCount) {
      const StreamCandidate *sc = &spList[spIdx];
      snprintf(lastBingeGroup, sizeof lastBingeGroup, "%s", sc->bingeGroup);
      if (curItem.isSeries && hasSerInfo && seasonIdx < serInfo.nseasons &&
          spSeason > 0 && spEpisode > 0) {
        const OtvSeason *sn = &serInfo.seasons[seasonIdx];
        int matchIdx = -1;
        for (int i = 0; i < sn->count; i++) {
          int s = sn->eps[i].season > 0 ? sn->eps[i].season : sn->seasonNum;
          if (s == spSeason && sn->eps[i].epNum == spEpisode) { matchIdx = i; break; }
        }
        if (matchIdx >= 0 && sn->count > 0) {
          OtvEpisode *tmpEps = malloc((size_t)sn->count * sizeof(OtvEpisode));
          if (tmpEps) {
            memcpy(tmpEps, sn->eps, (size_t)sn->count * sizeof(OtvEpisode));
            snprintf(tmpEps[matchIdx].streamUrl, sizeof tmpEps[matchIdx].streamUrl, "%s", sc->url);
            char ctype[24] = "", cid[128] = "";
            catalog_item_id(&curItem, ctype, sizeof ctype, cid, sizeof cid);
            const char *resolvedId = seriesImdbId[0] ? seriesImdbId
                                   : (hasTmdb && tmdbDet.imdbId[0]) ? tmdbDet.imdbId
                                   : (cid[0] && strncmp(curItem.tvgId, "tmdb:", 5) != 0) ? cid
                                   : "";
            player_set_series_id(curItem.seriesId);
            player_set_stremio_context(resolvedId, sc->bingeGroup);
            apply_stream_launch_params(sc);
            streams_cancel();
            stremio_cancel_subtitles();
            spOpen = 0;
            player_play_episode_list(curItem.title, tmpEps, sn->count, matchIdx, curItem.logo);
            free(tmpEps);
            sound_play(SND_PLAY);
            return 1;
          }
        }
      }
      OtvItem playIt = curItem;
      if (spSeason > 0 && spEpisode > 0) {
        snprintf(playIt.title, sizeof playIt.title, "%.180s - S%02dE%02d", curItem.title, spSeason, spEpisode);
      }
      snprintf(playIt.streamUrl, sizeof playIt.streamUrl, "%s", sc->url);
      snprintf(playIt.streams[0].url, sizeof playIt.streams[0].url, "%s", sc->url);
      playIt.nstreams = 1;
      playIt.activeStreamIdx = 0;
      playIt.isVod = !sc->isLive;
      playIt.isXtream = 0;
      apply_stream_launch_params(sc);
      streams_cancel();
      stremio_cancel_subtitles();
      spOpen = 0;
      player_play_item(&playIt, NULL, 0, 0);
      sound_play(SND_PLAY);
      return 1;
    }
    return 1;
  }

  if (k == K_BACK) {
    streams_cancel();
    stremio_cancel_subtitles();
    app_back();
    return 1;
  }

  if (curItem.isSeries) {
    int ns = hasSerInfo ? serInfo.nseasons : 0;
    int ne = (hasSerInfo && seasonIdx < ns) ? serInfo.seasons[seasonIdx].count : 0;

    if (focusRow == 0) {
      if (k == K_UP) { topnav_focus((int)activeModeTab); return 1; }
      if (k == K_LEFT) {
        if (seasonBtnFoc) {
          seasonBtnFoc = 0;
          if (ns > 0) seasonIdx = ns - 1;
          sound_focus();
        } else if (seasonIdx > 0) {
          seasonIdx--; epIdx = 0; epCol = 0; epTargetScrollY = 0;
          if (seriesIsCatalog && seriesTmdbId > 0 && hasSerInfo && seasonIdx < 64 && !seriesSeasonLoaded[seasonIdx]) {
            fetch_tmdb_season(seriesTmdbId, seasonIdx, serInfo.seasons[seasonIdx].seasonNum, detailGen);
          }
          sound_focus();
        }
        return 1;
      }
      if (k == K_RIGHT) {
        if (!seasonBtnFoc && seasonIdx + 1 < ns) {
          seasonIdx++; epIdx = 0; epCol = 0; epTargetScrollY = 0;
          if (seriesIsCatalog && seriesTmdbId > 0 && hasSerInfo && seasonIdx < 64 && !seriesSeasonLoaded[seasonIdx]) {
            fetch_tmdb_season(seriesTmdbId, seasonIdx, serInfo.seasons[seasonIdx].seasonNum, detailGen);
          }
          sound_focus();
        } else if (!seasonBtnFoc && ne > 0) {
          seasonBtnFoc = 1;
          sound_focus();
        }
        return 1;
      }
      if (k == K_DOWN && ne > 0) { focusRow = 1; seasonBtnFoc = 0; epIdx = 0; epCol = 0; epTargetScrollY = 0; sound_focus(); return 1; }
      if (k == K_OK && ne > 0) {
        if (seasonBtnFoc && ns > 0 && seasonIdx < ns) {
          const OtvSeason *sn = &serInfo.seasons[seasonIdx];
          int allWatched = 1;
          for (int i = 0; i < sn->count; i++) {
            if (!ep_is_watched(sn->eps[i].streamUrl)) { allWatched = 0; break; }
          }
          int markTo = !allWatched;
          for (int i = 0; i < sn->count; i++) {
            ep_mark_watched(sn->eps[i].streamUrl, markTo);
          }
          char msg[64];
          snprintf(msg, sizeof msg, markTo ? "Marked Season %d Watched" : "Marked Season %d Unwatched",
                   sn->seasonNum);
          toast(msg, 2000, "SERIES");
          sound_play(SND_TOGGLE);
          return 1;
        }
        focusRow = 1;
        seasonBtnFoc = 0;
        sound_focus();
        return 1;
      }
      return 1;
    } else {
      if (k == K_UP) {
        if (epIdx > 0) { epIdx--; ensure_ep_visible(); sound_focus(); }
        else { focusRow = 0; sound_focus(); }
        return 1;
      }
      if (k == K_RIGHT && epCol == 0) { epCol = 1; sound_focus(); return 1; }
      if (k == K_LEFT) {
        if (epCol == 1) { epCol = 0; sound_focus(); }
        return 1;
      }
      if (k == K_DOWN && epIdx + 1 < ne) {
        epIdx++;
        ensure_ep_visible();
        sound_focus();
        return 1;
      }
      if ((k == K_INFO || k == K_GREEN || k == K_YELLOW) && ne > 0) {
        const OtvSeason *sn = &serInfo.seasons[seasonIdx];
        int nw = ep_toggle_watched(sn->eps[epIdx].streamUrl);
        toast(nw ? "Marked as Watched" : "Marked as Unwatched", 1800, "SERIES");
        sound_play(SND_TOGGLE);
        return 1;
      }
      if (k == K_OK && ne > 0) {
        const OtvSeason *sn = &serInfo.seasons[seasonIdx];
        if (epCol == 1) {
          int nw = ep_toggle_watched(sn->eps[epIdx].streamUrl);
          toast(nw ? "Marked as Watched" : "Marked as Unwatched", 1800, "SERIES");
          sound_play(SND_TOGGLE);
          return 1;
        }
        if (seriesIsCatalog) {
          const OtvEpisode *ep = &sn->eps[epIdx];
          open_stream_picker_for(ep->season > 0 ? ep->season : sn->seasonNum, ep->epNum, ep->title);
          sound_play(SND_PLAY);
          return 1;
        }
        player_set_series_id(curItem.seriesId);
        video_set_proxy_headers("");
        video_set_ext_subs("");
        player_play_episode_list(curItem.title, sn->eps, sn->count, epIdx, curItem.logo);
        sound_play(SND_PLAY);
        return 1;
      }
      return 1;
    }
  }

  /* Movie Detail navigation */
  if (focusRow == 0) {
    const OtvCwItem *cw = cw_find(curItem.streamUrl);
    int nBtns = (cw && cw->posSec > 10.0) ? 3 : 2;
    if (k == K_UP) { topnav_focus((int)activeModeTab); return 1; }
    if (k == K_LEFT) {
      if (btnIdx > 0) { btnIdx--; sound_focus(); }
      return 1;
    }
    if (k == K_RIGHT && btnIdx + 1 < nBtns) { btnIdx++; sound_focus(); return 1; }
    if (k == K_DOWN && hasTmdb && tmdbDet.ncast > 0) { focusRow = 1; castIdx = 0; sound_focus(); return 1; }
    if (k == K_OK) {
      if (catalog_is_item(&curItem) || !curItem.streamUrl[0]) {
        open_stream_picker();
        sound_play(SND_PLAY);
        return 1;
      }
      if (nBtns == 3) {
        if (btnIdx == 0) {
          video_set_proxy_headers("");
          video_set_ext_subs("");
          player_play_item_at(&curItem, NULL, 0, 0, cw->posSec);
        } else if (btnIdx == 1) {
          video_set_proxy_headers("");
          video_set_ext_subs("");
          player_play_item_at(&curItem, NULL, 0, 0, 0.0);
        } else {
          plat_play_external(curItem.streamUrl, curItem.title);
        }
      } else {
        if (btnIdx == 0) {
          video_set_proxy_headers("");
          video_set_ext_subs("");
          player_play_item(&curItem, NULL, 0, 0);
        } else {
          plat_play_external(curItem.streamUrl, curItem.title);
        }
      }
      sound_play(SND_PLAY);
      return 1;
    }
    return 1;
  } else {
    if (k == K_UP) { focusRow = 0; sound_focus(); return 1; }
    if (k == K_LEFT) {
      if (castIdx > 0) { castIdx--; sound_focus(); }
      return 1;
    }
    if (k == K_RIGHT && hasTmdb && castIdx + 1 < tmdbDet.ncast && castIdx < 7) { castIdx++; sound_focus(); return 1; }
    if (k == K_OK && hasTmdb && castIdx < tmdbDet.ncast) {
      app_go(SCR_SEARCH, tmdbDet.cast[castIdx].name, 0);
      sound_play(SND_PLAY);
      return 1;
    }
    return 1;
  }
}

static void detail_tick(float dt) {
  epScrollY += (epTargetScrollY - epScrollY) * clampf(dt * 12.0f, 0.0f, 1.0f);
}

static void detail_draw(void) {
  /* Full-bleed Hero Backdrop with smooth obsidian/slate left + bottom gradients */
  gfx_rect(0, 0, SB_W, SB_H, CANVAS_BG);
  const char *bdUrl = (hasTmdb && tmdbDet.backdropUrl[0]) ? tmdbDet.backdropUrl
                    : (hasSerInfo && serInfo.backdrop[0]) ? serInfo.backdrop
                    : NULL;
  if (bdUrl) {
    float asp = 0.0f;
    GLuint btex = img_get(bdUrl, 1280, 720, &asp);
    if (btex) {
      gfx_opacity_push(0.55f);
      gfx_image(btex, 0, 0, SB_W, SB_H, 0, 0xffffffffu, 0, 0, 1, 1);
      gfx_opacity_pop();
    }
  }
  gfx_rrect_h(0, 0, SB_W * 0.68f, SB_H, 0.0f, RGBA(11, 14, 22, 248), RGBA(11, 14, 22, 28));
  gfx_rrect_h(SB_W * 0.68f, 0, SB_W * 0.32f, SB_H, 0.0f, RGBA(11, 14, 22, 28), RGBA(11, 14, 22, 165));
  gfx_rrect_v(0, SB_H * 0.24f, SB_W, SB_H * 0.76f, 0.0f, RGBA(11, 14, 22, 12), CANVAS_BG);
  gfx_rrect_v(0, 0, SB_W, 180.0f, 0.0f, RGBA(11, 14, 22, 170), RGBA(11, 14, 22, 0));

  /* Left Poster (clean 2:3 aspect ratio, clears horizontal top bar) */
  float px = 68.0f, py = 108.0f, pw = 340.0f, ph = 510.0f;
  const char *pUrl = (hasTmdb && tmdbDet.posterUrl[0]) ? tmdbDet.posterUrl : curItem.logo;
  int drewPoster = 0;
  gfx_rrect(px, py, pw, ph, 18.0f, RGB(18, 23, 36));
  if (pUrl && *pUrl) {
    float asp = 0.0f;
    GLuint ptex = img_get(pUrl, 340, 510, &asp);
    if (ptex) {
      float dw = pw, dh = ph;
      if (asp > 0.01f) {
        if (dw / dh > asp) { dw = dh * asp; }
        else { dh = dw / asp; }
      }
      gfx_image(ptex, px + (pw - dw) * 0.5f, py + (ph - dh) * 0.5f, dw, dh, 18.0f, 0xffffffffu, 0, 0, 1, 1);
      drewPoster = 1;
    }
  }
  if (!drewPoster) draw_placeholder_label(curItem.title, px, py, pw, ph, 18.0f);
  gfx_ring(px, py, pw, ph, 18.0f, 1.5f, RGBA(255, 255, 255, 42));

  /* Right Info Column */
  float ix = 448.0f;
  float iw = SB_W - ix - 68.0f;
  const char *title = (hasTmdb && tmdbDet.title[0]) ? tmdbDet.title : curItem.title;
  text_draw(title, ix, 108.0f, 48, 800, RGB(255, 255, 255), 0, iw, ALIGN_LEFT);

  /* Metadata Hierarchy: IMDb / TMDB rating badges + year + runtime */
  float mx = ix;
  float my = 176.0f;
  if (hasTmdb && tmdbDet.imdbRating[0]) {
    char pill[32];
    snprintf(pill, sizeof pill, "IMDb %s", tmdbDet.imdbRating);
    float bpw = text_width(pill, 18, 800, 0) + 26.0f;
    gfx_rrect(mx, my, bpw, 36.0f, 10.0f, RGBA(245, 197, 24, 46));
    gfx_ring(mx, my, bpw, 36.0f, 10.0f, 1.5f, RGB(245, 197, 24));
    text_draw(pill, mx + bpw * 0.5f, my + 8.0f, 18, 800, RGB(245, 197, 24), 0, 0, ALIGN_CENTER);
    mx += bpw + 12.0f;
  }
  if (hasTmdb && tmdbDet.tmdbRating[0]) {
    char pill[32];
    snprintf(pill, sizeof pill, "TMDB %s", tmdbDet.tmdbRating);
    float bpw = text_width(pill, 18, 800, 0) + 26.0f;
    gfx_rrect(mx, my, bpw, 36.0f, 10.0f, RGBA(0, 229, 255, 36));
    gfx_ring(mx, my, bpw, 36.0f, 10.0f, 1.5f, FOCUS_CYAN);
    text_draw(pill, mx + bpw * 0.5f, my + 8.0f, 18, 800, FOCUS_CYAN, 0, 0, ALIGN_CENTER);
    mx += bpw + 12.0f;
  }
  {
    int yrVal = (hasTmdb && tmdbDet.year > 0) ? tmdbDet.year : atoi(curItem.releaseDate);
    if (yrVal > 1800) {
      char ybuf[16];
      snprintf(ybuf, sizeof ybuf, "%d", yrVal);
      float yw = text_width(ybuf, 18, 700, 0) + 24.0f;
      gfx_rrect(mx, my, yw, 36.0f, 10.0f, RGBA(255, 255, 255, 22));
      gfx_ring(mx, my, yw, 36.0f, 10.0f, 1.0f, RGBA(255, 255, 255, 42));
      text_draw(ybuf, mx + yw * 0.5f, my + 8.0f, 18, 700, RGB(226, 232, 240), 0, 0, ALIGN_CENTER);
      mx += yw + 12.0f;
    }
  }
  if (hasTmdb && tmdbDet.runtime[0]) {
    float rw = text_width(tmdbDet.runtime, 18, 700, 0) + 24.0f;
    gfx_rrect(mx, my, rw, 36.0f, 10.0f, RGBA(255, 255, 255, 22));
    gfx_ring(mx, my, rw, 36.0f, 10.0f, 1.0f, RGBA(255, 255, 255, 42));
    text_draw(tmdbDet.runtime, mx + rw * 0.5f, my + 8.0f, 18, 700, RGB(226, 232, 240), 0, 0, ALIGN_CENTER);
    mx += rw + 12.0f;
  }

  /* Genre pills row */
  {
    const char *gsrc = (hasTmdb && tmdbDet.genres[0]) ? tmdbDet.genres : curItem.category;
    if (gsrc && *gsrc) {
      float gx = ix, gy = 226.0f;
      char gbuf[256];
      snprintf(gbuf, sizeof gbuf, "%s", gsrc);
      char *tok = gbuf;
      int gcnt = 0;
      while (*tok && gcnt < 4) {
        while (*tok == ' ' || *tok == ',' || *tok == '/' || *tok == '|') tok++;
        if (!*tok) break;
        char *end = tok;
        while (*end && *end != ',' && *end != '/' && *end != '|') end++;
        char saved = *end;
        *end = 0;
        size_t gl = strlen(tok);
        while (gl > 0 && tok[gl - 1] == ' ') tok[--gl] = 0;
        if (gl > 0) {
          float gw = text_width(tok, 16, 600, 0) + 26.0f;
          if (gx + gw <= ix + iw) {
            gfx_rrect(gx, gy, gw, 32.0f, 16.0f, RGBA(30, 41, 59, 200));
            gfx_ring(gx, gy, gw, 32.0f, 16.0f, 1.0f, RGBA(148, 163, 184, 70));
            text_draw(tok, gx + gw * 0.5f, gy + 7.0f, 16, 600, RGB(203, 213, 225), 0, 0, ALIGN_CENTER);
            gx += gw + 10.0f;
            gcnt++;
          }
        }
        if (!saved) break;
        tok = end + 1;
      }
    }
  }

  const char *plot = (hasTmdb && tmdbDet.overview[0]) ? tmdbDet.overview
                   : (hasSerInfo && serInfo.plot[0]) ? serInfo.plot
                   : curItem.plot;
  if (plot && *plot) {
    text_draw_wrapped(plot, ix, 274.0f, iw, 4, 21, 400, RGBA(226, 232, 240, 235), 0, ALIGN_LEFT, 30.0f);
  } else if (loadingTmdb || loadingSeries) {
    text_draw("Loading details...", ix, 274.0f, 21, 500, RGBA(148, 163, 184, 205), 0, iw, ALIGN_LEFT);
  }

  if (curItem.isSeries) {
    /* Seasons Pills + right-aligned Mark Season Watched toggle */
    if (hasSerInfo && serInfo.nseasons > 0) {
      const OtvSeason *sn = &serInfo.seasons[seasonIdx];
      int watchedCnt = 0;
      int nextUpIdx = -1;
      for (int i = 0; i < sn->count; i++) {
        if (ep_is_watched(sn->eps[i].streamUrl)) watchedCnt++;
        else if (nextUpIdx < 0) nextUpIdx = i;
      }
      int allWatched = (sn->count > 0 && watchedCnt == sn->count);
      const char *btnLbl = allWatched ? "Mark Unwatched" : "Mark Season Watched";
      float btnW = (sn->count > 0) ? (text_width(btnLbl, 18, 700, 0) + 40.0f) : 0.0f;
      float btnX = SB_W - 68.0f - btnW;
      float pillMaxX = (sn->count > 0) ? (btnX - 18.0f) : (SB_W - 68.0f);

      float sx = ix, sy = 418.0f;
      for (int i = 0; i < serInfo.nseasons; i++) {
        char sl[32];
        snprintf(sl, sizeof sl, "Season %d", serInfo.seasons[i].seasonNum);
        float tw = text_width(sl, 20, 700, 0);
        float sw = tw + 38.0f;
        if (sx + sw > pillMaxX) break;
        int foc = (focusRow == 0 && !topNav.active && !seasonBtnFoc && seasonIdx == i);
        int act = (seasonIdx == i);
        if (foc) {
          gfx_scale_push(1.06f, 1.06f, sx + sw * 0.5f, sy + 23.0f);
          gfx_rrect(sx, sy, sw, 46.0f, 23.0f, FOCUS_CYAN);
          draw_focus_frame(sx, sy, sw, 46.0f, 23.0f);
          text_draw(sl, sx + sw * 0.5f, sy + 12.0f, 20, 800, RGB(8, 12, 20), 0, 0, ALIGN_CENTER);
          gfx_scale_pop();
        } else if (act) {
          gfx_rrect(sx, sy, sw, 46.0f, 23.0f, RGBA(0, 229, 255, 44));
          gfx_ring(sx, sy, sw, 46.0f, 23.0f, 1.8f, FOCUS_CYAN);
          text_draw(sl, sx + sw * 0.5f, sy + 12.0f, 20, 700, RGB(255, 255, 255), 0, 0, ALIGN_CENTER);
        } else {
          gfx_rrect(sx, sy, sw, 46.0f, 23.0f, RGBA(28, 36, 54, 210));
          gfx_ring(sx, sy, sw, 46.0f, 23.0f, 1.0f, RGBA(148, 163, 184, 55));
          text_draw(sl, sx + sw * 0.5f, sy + 12.0f, 20, 600, RGBA(226, 232, 240, 230), 0, 0, ALIGN_CENTER);
        }
        sx += sw + 14.0f;
      }

      if (sn->count > 0) {
        int bfoc = (focusRow == 0 && !topNav.active && seasonBtnFoc);
        if (bfoc) {
          gfx_scale_push(1.06f, 1.06f, btnX + btnW * 0.5f, sy + 23.0f);
          gfx_rrect(btnX, sy, btnW, 46.0f, 23.0f, FOCUS_CYAN);
          draw_focus_frame(btnX, sy, btnW, 46.0f, 23.0f);
          text_draw(btnLbl, btnX + btnW * 0.5f, sy + 13.0f, 18, 800, RGB(8, 12, 20), 0, 0, ALIGN_CENTER);
          gfx_scale_pop();
        } else if (allWatched) {
          gfx_rrect(btnX, sy, btnW, 46.0f, 23.0f, RGBA(16, 185, 129, 38));
          gfx_ring(btnX, sy, btnW, 46.0f, 23.0f, 1.2f, RGBA(52, 211, 153, 140));
          text_draw(btnLbl, btnX + btnW * 0.5f, sy + 13.0f, 18, 700, RGB(52, 211, 153), 0, 0, ALIGN_CENTER);
        } else {
          gfx_rrect(btnX, sy, btnW, 46.0f, 23.0f, RGBA(28, 36, 54, 210));
          gfx_ring(btnX, sy, btnW, 46.0f, 23.0f, 1.0f, RGBA(148, 163, 184, 72));
          text_draw(btnLbl, btnX + btnW * 0.5f, sy + 13.0f, 18, 600, RGBA(226, 232, 240, 235), 0, 0, ALIGN_CENTER);
        }
      }

      /* Season watched summary + mini progress bar */
      {
        char sum[96];
        snprintf(sum, sizeof sum, "Season %d  ·  %d / %d watched", sn->seasonNum, watchedCnt, sn->count);
        text_draw(sum, ix, 480.0f, 18, 700, RGBA(226, 232, 240, 235), 0, 0, ALIGN_LEFT);
        float pbx = ix + 300.0f, pby = 487.0f, pbw = 200.0f;
        gfx_rrect(pbx, pby, pbw, 6.0f, 3.0f, RGBA(255, 255, 255, 34));
        if (sn->count > 0 && watchedCnt > 0) {
          float frac = (float)watchedCnt / (float)sn->count;
          gfx_rrect(pbx, pby, pbw * frac, 6.0f, 3.0f, RGB(52, 211, 153));
        }
        const char *hint = seriesIsCatalog ? "OK: Find Streams   ·   Right: Toggle Watched"
                                           : "OK: Play   ·   Right: Toggle Watched";
        text_draw(hint, ix + iw, 480.0f, 16, 500, RGBA(148, 163, 184, 215), 0, 0, ALIGN_RIGHT);
      }

      /* Episodes List (strictly culled to visible viewport) */
      float ey0 = EP_VIEW_Y;
      if (sn->count == 0) {
        char lmsg[96];
        if (seasonIdx < 64 && seriesSeasonLoading[seasonIdx]) {
          snprintf(lmsg, sizeof lmsg, "Loading Season %d episodes...", sn->seasonNum);
        } else {
          snprintf(lmsg, sizeof lmsg, "No episodes available for Season %d.", sn->seasonNum);
        }
        text_draw(lmsg, ix + 12.0f, ey0 + 24.0f, 20, 600, RGBA(148, 163, 184, 220), 0, iw - 24.0f, ALIGN_LEFT);
      }
      int firstEp = (int)(epScrollY / EP_ROW_H);
      if (firstEp < 0) firstEp = 0;
      int lastEp = (int)((epScrollY + EP_VIEW_H + EP_ROW_H) / EP_ROW_H);
      if (lastEp >= sn->count) lastEp = sn->count - 1;
      for (int i = firstEp; i <= lastEp; i++) {
        float ey = ey0 + i * EP_ROW_H - epScrollY;
        if (ey + EP_CARD_H < ey0 - 8.0f || ey > SB_H - 18.0f) continue;
        const OtvEpisode *ep = &sn->eps[i];
        int focRow = (focusRow == 1 && !topNav.active && epIdx == i);
        int foc = (focRow && epCol == 0);
        int focWatch = (focRow && epCol == 1);
        int watched = ep_is_watched(ep->streamUrl);
        const OtvCwItem *epCw = (!watched) ? cw_find(ep->streamUrl) : NULL;
        int isResume = (epCw && epCw->posSec > 10.0);
        int isNextUp = (!watched && !isResume && i == nextUpIdx);

        float ex = ix + 10.0f, ew = iw - 20.0f;
        if (foc) gfx_scale_push(1.02f, 1.04f, ex + ew * 0.5f, ey + EP_CARD_H * 0.5f);
        uint32_t rowBg = foc ? FOCUS_CYAN : (watched ? RGBA(18, 38, 34, 215) : RGBA(24, 30, 44, 215));
        gfx_rrect(ex, ey, ew, EP_CARD_H, 16.0f, rowBg);
        if (foc) {
          draw_focus_frame(ex, ey, ew, EP_CARD_H, 16.0f);
        } else {
          uint32_t rowBd = watched ? RGBA(52, 211, 153, 95)
                         : isResume ? RGBA(0, 229, 255, 105)
                         : isNextUp ? RGBA(245, 197, 24, 95)
                         : RGBA(255, 255, 255, 28);
          gfx_ring(ex, ey, ew, EP_CARD_H, 16.0f, 1.2f, rowBd);
        }

        /* Optional episode thumbnail or crisp episode number pill */
        float textX = ex + 104.0f;
        int hasThumb = 0;
        if (ep->thumb[0]) {
          float tasp = 0.0f;
          GLuint ttex = img_get(ep->thumb, 128, 72, &tasp);
          if (ttex) {
            gfx_image(ttex, ex + 14.0f, ey + 9.0f, 128.0f, 72.0f, 10.0f, 0xffffffffu, 0, 0, 1, 1);
            hasThumb = 1;
          }
        }
        char epCode[16];
        snprintf(epCode, sizeof epCode, "E%02d", ep->epNum);
        if (hasThumb) {
          gfx_rrect(ex + 20.0f, ey + 52.0f, 52.0f, 24.0f, 6.0f, RGBA(10, 14, 24, 225));
          text_draw(epCode, ex + 46.0f, ey + 56.0f, 14, 800, FOCUS_CYAN, 0, 0, ALIGN_CENTER);
          textX = ex + 158.0f;
        } else {
          uint32_t numBg = foc ? RGB(8, 12, 20) : (watched ? RGBA(52, 211, 153, 55) : RGBA(255, 255, 255, 24));
          uint32_t numFg = foc ? FOCUS_CYAN : (watched ? RGB(52, 211, 153) : RGB(226, 232, 240));
          gfx_rrect(ex + 16.0f, ey + 21.0f, 72.0f, 48.0f, 12.0f, numBg);
          text_draw(epCode, ex + 52.0f, ey + 33.0f, 20, 800, numFg, 0, 0, ALIGN_CENTER);
        }

        /* Title & optional duration subtitle */
        int hasDur = (ep->duration[0] && strcmp(ep->duration, "0") != 0 && strcmp(ep->duration, "00:00:00") != 0);
        float titleMaxW = ew - (textX - ex) - 210.0f;
        float titleY = hasDur ? (ey + 18.0f) : (ey + 31.0f);
        uint32_t titleFg = foc ? RGB(8, 12, 20) : (watched ? RGBA(203, 213, 225, 220) : RGB(248, 250, 252));
        text_draw(ep->title, textX, titleY, 22, 700, titleFg, 0, titleMaxW, ALIGN_LEFT);
        if (hasDur) {
          text_draw(ep->duration, textX, ey + 50.0f, 16, 500,
                    foc ? RGBA(15, 23, 42, 215) : RGBA(148, 163, 184, 225), 0, titleMaxW, ALIGN_LEFT);
        }

        /* Status pill on right: WATCHED / RESUME / NEXT UP / MARK WATCHED */
        const char *stTxt = NULL;
        char resTxt[32];
        uint32_t stBg = 0, stFg = 0;
        if (watched) {
          stTxt = "\xe2\x9c\x93 WATCHED";
          stBg = foc ? RGB(8, 12, 20) : RGBA(16, 185, 129, 52);
          stFg = RGB(52, 211, 153);
        } else if (isResume) {
          int rm = (int)(epCw->posSec / 60.0);
          snprintf(resTxt, sizeof resTxt, "RESUME · %dm", rm > 0 ? rm : 1);
          stTxt = resTxt;
          stBg = foc ? RGB(8, 12, 20) : RGBA(0, 229, 255, 42);
          stFg = FOCUS_CYAN;
        } else if (isNextUp) {
          stTxt = "NEXT UP";
          stBg = foc ? RGB(8, 12, 20) : RGBA(245, 197, 24, 42);
          stFg = RGB(245, 197, 24);
        }
        if (focWatch && !watched) {
          stTxt = "MARK WATCHED";
          stBg = FOCUS_CYAN;
          stFg = RGB(8, 12, 20);
        } else if (focWatch && watched) {
          stTxt = "\xe2\x9c\x93 WATCHED";
          stBg = RGB(52, 211, 153);
          stFg = RGB(8, 12, 20);
        }
        if (stTxt) {
          float sw = text_width(stTxt, 15, 800, 0) + 26.0f;
          float sx = ex + ew - sw - 18.0f;
          float sy = ey + 28.0f;
          if (focWatch) gfx_scale_push(1.06f, 1.06f, sx + sw * 0.5f, sy + 17.0f);
          gfx_rrect(sx, sy, sw, 34.0f, 10.0f, stBg);
          if (focWatch) {
            draw_focus_frame(sx, sy, sw, 34.0f, 10.0f);
          } else {
            gfx_ring(sx, sy, sw, 34.0f, 10.0f, 1.2f, stFg);
          }
          text_draw(stTxt, sx + sw * 0.5f, sy + 8.0f, 15, 800, stFg, 0, 0, ALIGN_CENTER);
          if (focWatch) gfx_scale_pop();
        }

        /* Thin bottom progress bar for in-progress episodes */
        if (isResume && epCw->durSec > 10.0) {
          float pct = clampf((float)(epCw->posSec / epCw->durSec), 0.04f, 1.0f);
          float barW = ew - (textX - ex) - 24.0f;
          gfx_rrect(textX, ey + EP_CARD_H - 10.0f, barW, 4.0f, 2.0f,
                    foc ? RGBA(8, 12, 20, 80) : RGBA(255, 255, 255, 34));
          gfx_rrect(textX, ey + EP_CARD_H - 10.0f, barW * pct, 4.0f, 2.0f,
                    foc ? RGB(8, 12, 20) : FOCUS_CYAN);
        }
        if (foc) gfx_scale_pop();
      }
    } else if (loadingSeries) {
      text_draw("Loading seasons & episodes...", ix, 424.0f, 20, 600, RGBA(148, 163, 184, 215), 0, iw, ALIGN_LEFT);
    } else if (seriesIsCatalog) {
      text_draw("No episode metadata available for this series.", ix, 424.0f, 20, 600, RGBA(148, 163, 184, 215), 0, iw, ALIGN_LEFT);
    }
    if (spOpen) draw_stream_picker();
    return;
  }

  /* Movie Action Buttons */
  const OtvCwItem *cw = cw_find(curItem.streamUrl);
  int nBtns = (cw && cw->posSec > 10.0) ? 3 : 2;
  const char *btns3[3] = { "Resume", "Start from Beginning", "Open in VLC" };
  const char *btns2[2] = { "Play Movie", "Open in VLC" };
  const char **btns = (nBtns == 3) ? btns3 : btns2;
  float bx = ix, by = 418.0f;
  for (int i = 0; i < nBtns; i++) {
    float bw = 252.0f, bh = 60.0f;
    int foc = (focusRow == 0 && !topNav.active && btnIdx == i);
    if (foc) {
      gfx_scale_push(1.06f, 1.06f, bx + bw * 0.5f, by + bh * 0.5f);
      gfx_rrect(bx, by, bw, bh, 16.0f, FOCUS_CYAN);
      draw_focus_frame(bx, by, bw, bh, 16.0f);
      text_draw(btns[i], bx + bw * 0.5f, by + 17.0f, 22, 800, RGB(8, 12, 20), 0, 0, ALIGN_CENTER);
      gfx_scale_pop();
    } else {
      gfx_rrect(bx, by, bw, bh, 16.0f, RGBA(26, 33, 50, 220));
      gfx_ring(bx, by, bw, bh, 16.0f, 1.4f, RGBA(255, 255, 255, 45));
      text_draw(btns[i], bx + bw * 0.5f, by + 17.0f, 22, 600, RGB(241, 245, 249), 0, 0, ALIGN_CENTER);
    }
    bx += bw + 22.0f;
  }

  /* Top Cast Row */
  if (hasTmdb && tmdbDet.ncast > 0) {
    text_draw("Top Cast (OK to search films)", ix, 526.0f, 22, 700, RGB(226, 232, 240), 0, 0, ALIGN_LEFT);
    int show = tmdbDet.ncast < 8 ? tmdbDet.ncast : 8;
    float cx0 = ix, cy = 568.0f, cw = 164.0f, ch = 238.0f, gap = 18.0f;
    for (int i = 0; i < show; i++) {
      float cx = cx0 + i * (cw + gap);
      if (cx + cw > SB_W - 48.0f) break;
      int foc = (focusRow == 1 && !topNav.active && castIdx == i);
      if (foc) gfx_scale_push(1.06f, 1.06f, cx + cw * 0.5f, cy + ch * 0.5f);
      gfx_rrect(cx, cy, cw, ch, 16.0f, RGB(20, 26, 40));
      int drewCast = 0;
      if (tmdbDet.cast[i].profileUrl[0]) {
        float asp = 0.0f;
        GLuint ctex = img_get(tmdbDet.cast[i].profileUrl, 132, 136, &asp);
        if (ctex) {
          gfx_image(ctex, cx + 16.0f, cy + 14.0f, 132.0f, 136.0f, 12.0f, 0xffffffffu, 0, 0, 1, 1);
          drewCast = 1;
        }
      }
      if (!drewCast) draw_placeholder_label(tmdbDet.cast[i].name, cx + 16.0f, cy + 14.0f, 132.0f, 136.0f, 12.0f);
      text_draw(tmdbDet.cast[i].name, cx + cw * 0.5f, cy + 160.0f, 17, 700,
                foc ? RGB(255, 255, 255) : RGB(241, 245, 249), 0, cw - 16.0f, ALIGN_CENTER);
      text_draw(tmdbDet.cast[i].character, cx + cw * 0.5f, cy + 190.0f, 14, 500,
                RGBA(148, 163, 184, 225), 0, cw - 16.0f, ALIGN_CENTER);
      if (foc) {
        draw_focus_frame(cx, cy, cw, ch, 16.0f);
        gfx_scale_pop();
      } else {
        gfx_ring(cx, cy, cw, ch, 16.0f, 1.0f, RGBA(148, 163, 184, 48));
      }
    }
  }
  if (spOpen) draw_stream_picker();
}

void detail_register(void) {
  static Screen sc = {
    .enter = detail_enter,
    .key = detail_key,
    .tick = detail_tick,
    .draw = detail_draw
  };
  app_register(SCR_DETAIL, &sc);
}
