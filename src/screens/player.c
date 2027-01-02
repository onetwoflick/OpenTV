#include "screens/player.h"
#include "core/app.h"
#include "core/cw.h"
#include "core/lang.h"
#include "core/checkpoint.h"
#include "core/lineup.h"
#include "core/stream_recovery.h"
#include "core/track_panel.h"
#include "core/player_ux.h"
#include "core/live_history.h"
#include "core/ep_watched.h"
#include "core/streams.h"
#include <SDL2/SDL.h>
#include "core/keys.h"
#include "core/store.h"
#include "core/video.h"
#include "core/xtream.h"
#include "platform/plat.h"
#include "ui/gfx.h"
#include "ui/glass.h"
#include "ui/text.h"
#include "ui/sound.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int pOpen = 0;
static int pIsLive = 0;
static OtvItem curItem;
static char curTitle[256];
static char curSub[128];
static char curUrl[OTV_URL_MAX];

static LiveLineup liveLineup;
static int streamIdx = 0;
static int subPos = -1;

/* OSD & HUD state */
static Tween osdAlpha;
static double osdHideAt = 0;
static int osdVisible = 0;
static int osdRow = 0; /* 0 = seekbar/live, 1 = VOD action dock */
static int panelMode = 0; /* 0 = none, 1 = Audio, 2 = Subtitles menu, 3 = Info, 4 = Subtitle Languages */
static int lastOsdOpenSent = -1;
static int panelIdx = 0;
static int panelScroll = 0;
static VidTrack panelTracks[16];
static int panelTrackCount = 0;
static SeekAccel seekAccel;
static double seekBadgeUntil = 0;
static char seekBadgeTxt[24];
static SleepTimer sleepTimer;
static NextEpPrompt nextEp;
static int nextEpRemain = 0;
static OtvEpisode *seasonEps = NULL;
static int seasonEpCount = 0;
static int seasonEpIdx = 0;
static char curSeriesTitle[256];
static char curSeriesPoster[512];
static long curSeriesId = 0;
static char curStremioId[128];
static char curBingeGroup[128];
static char curEpWatchKey[256];
static int  stremioCtxArmed = 0;
static unsigned nextEpStreamGen = 0;
static int  nextEpFetching = 0;
static int  nextEpLaunched = 0;

void player_set_series_id(long seriesId) { curSeriesId = seriesId; }

void player_set_stremio_context(const char *stremioId, const char *bingeGroup) {
  if (nextEpFetching) {
    streams_cancel();
    nextEpFetching = 0;
  }
  nextEpLaunched = 0;
  snprintf(curStremioId, sizeof curStremioId, "%s", stremioId ? stremioId : "");
  snprintf(curBingeGroup, sizeof curBingeGroup, "%s", bingeGroup ? bingeGroup : "");
  stremioCtxArmed = (curStremioId[0] != 0);
}

static void clear_season_eps(void) {
  if (nextEpFetching) {
    streams_cancel();
    nextEpFetching = 0;
  }
  nextEpLaunched = 0;
  free(seasonEps); seasonEps = NULL; seasonEpCount = 0; seasonEpIdx = 0;
  curSeriesTitle[0] = 0; curSeriesPoster[0] = 0;
  curStremioId[0] = 0; curBingeGroup[0] = 0; curEpWatchKey[0] = 0;
  stremioCtxArmed = 0;
}
static int dockIdx = 1; /* 1 = Play/Pause default */
static int liveHudFocus = 0; /* 0 = channel zap, 1 = HUD button row */
static int liveBtnIdx = 0;   /* 0 = Fav, 1 = Aspect, 2 = Stream (if multi) */

/* Direct channel number entry */
static char numBuf[8];
static int numLen = 0;
static double numExpireAt = 0;

/* Speed presets */
static const float SPEEDS[] = { 0.5f, 0.75f, 1.0f, 1.25f, 1.5f, 2.0f };
static int speedIdx = 2;
static int aspectMode = 0;
static const char *ASPECT_NAMES[3] = { "Auto", "16:9 Fill", "Zoom" };

static const char *DOCK_LABELS[10] = {
  "-10s", "Pause", "+10s", "1.0x", "Audio", "Subs", "Info", "Sleep", "Restart", "VLC"
};

static void show_osd(float seconds) {
  osdVisible = 1;
  osdHideAt = app_now() + seconds;
  tween_to(&osdAlpha, 1.0f, 0.18f, EASE_OUT);
}

static void cycle_aspect(void) {
  aspectMode = (aspectMode + 1) % 3;
  video_set_aspect(aspectMode);
  if (pIsLive) store_set("live_aspect", aspectMode == 1 ? "fill" : aspectMode == 2 ? "zoom" : "auto");
  char msg[64];
  snprintf(msg, sizeof msg, "Picture: %s", ASPECT_NAMES[aspectMode]);
  toast(msg, 2000, "ASPECT");
  show_osd(4.0f);
}

static void hide_osd(void) {
  osdVisible = 0;
  tween_to(&osdAlpha, 0.0f, 0.22f, EASE_OUT);
}

static void fmt_time(double sec, char *out, size_t cap) {
  if (sec < 0) sec = 0;
  int s = (int)sec;
  int h = s / 3600;
  int m = (s % 3600) / 60;
  int r = s % 60;
  if (h > 0) snprintf(out, cap, "%d:%02d:%02d", h, m, r);
  else snprintf(out, cap, "%02d:%02d", m, r);
}

static PlaybackCheckpoint checkpoint;
static StreamRecovery recovery;
static StreamMemory streamMem;

static uint64_t current_channel_key(const OtvItem *it) {
  return it ? stream_mem_hash(it->title, it->streamId) : 0ULL;
}

#define OTV_CYAN RGB(0, 229, 255)
#define OTV_WHITE_EDGE RGBA(255, 255, 255, 235)
#define OTV_INK RGB(8, 12, 20)

static void draw_focus_pill(float x, float y, float w, float h, float r) {
  gfx_ring_out(x, y, w, h, r, 2.5f, RGBA(0, 229, 255, 115));
  gfx_rrect(x, y, w, h, r, OTV_CYAN);
  gfx_ring(x + 1.5f, y + 1.5f, w - 3.0f, h - 3.0f, r > 1.5f ? r - 1.5f : r, 1.5f, OTV_WHITE_EDGE);
}

static void append_lang_token(char *buf, size_t cap, const char *tok) {
  if (!tok || !*tok) return;
  size_t len = strlen(buf);
  if (len > 0) {
    const char *p = buf;
    size_t tlen = strlen(tok);
    while (*p) {
      const char *comma = strchr(p, ',');
      size_t seg = comma ? (size_t)(comma - p) : strlen(p);
      if (seg == tlen) {
        int eq = 1;
        for (size_t i = 0; i < tlen; i++) {
          if (otv_lang_lower(p[i]) != otv_lang_lower(tok[i])) { eq = 0; break; }
        }
        if (eq) return;
      }
      if (!comma) break;
      p = comma + 1;
    }
    if (len + 1 < cap) { buf[len++] = ','; buf[len] = 0; }
  }
  if (len < cap - 1) snprintf(buf + len, cap - len, "%s", tok);
}

static void append_lang_pref(char *buf, size_t cap, const char *pref) {
  const OtvLangDef *d = lang_find(pref);
  if (!d) {
    if (pref && *pref && !otv_lang_eq_ci(pref, "off") && !otv_lang_eq_ci(pref, "none") && !otv_lang_eq_ci(pref, "orig"))
      append_lang_token(buf, cap, pref);
    return;
  }
  if (otv_lang_eq_ci(d->iso2, "off") || otv_lang_eq_ci(d->iso2, "orig")) return;
  append_lang_token(buf, cap, d->iso2);
  append_lang_token(buf, cap, d->iso3);
  if (d->iso3Alt[0]) append_lang_token(buf, cap, d->iso3Alt);
}

static void apply_lang_prefs(void) {
  const char *a1 = store_get(PREF_AUDIO_PRIMARY, PREF_AUDIO_PRIMARY_DEFAULT);
  const char *a2 = store_get(PREF_AUDIO_SECONDARY, PREF_AUDIO_SECONDARY_DEFAULT);
  const char *sub = store_get(PREF_SUBTITLE_DEFAULT, PREF_SUBTITLE_DEFAULT_VAL);
  char aBuf[128] = "";
  append_lang_pref(aBuf, sizeof aBuf, a1);
  append_lang_pref(aBuf, sizeof aBuf, a2);
  video_set_preferred_audio(aBuf);

  if (!sub || !*sub || otv_lang_eq_ci(sub, "off") || otv_lang_eq_ci(sub, "none")) {
    video_set_preferred_text("off");
  } else {
    char tBuf[64] = "";
    append_lang_pref(tBuf, sizeof tBuf, sub);
    video_set_preferred_text(tBuf[0] ? tBuf : "off");
  }
}

static double pendingSeekSec = 0.0;
static int    debSeekActive = 0;
static double debSeekTarget = 0.0;
static uint32_t debSeekCommitAt = 0;

static void start_stream(const char *url, int isLive) {
  checkpoint = (PlaybackCheckpoint){.lastMs = SDL_GetTicks()};
  seekBadgeUntil = 0;
  seekBadgeTxt[0] = 0;
  numExpireAt = 0;
  panelMode = 0;
  panelIdx = 0;
  panelScroll = 0;
  panelTrackCount = 0;
  snprintf(curUrl, sizeof curUrl, "%s", url ? url : "");
  video_set_window(0, 0, SB_W, SB_H);
  video_set_live(isLive);
  apply_lang_prefs();
  if (!isLive && pendingSeekSec > 0.0) {
    double startAt = pendingSeekSec;
    pendingSeekSec = 0.0;
    video_load_at(curUrl, startAt);
  } else {
    video_load(curUrl);
  }
}

static void play_item_internal(const OtvItem *item, const OtvItem *source, const int *indices, int count, int idx) {
  if (!item) return;
  memset(&curItem, 0, sizeof curItem);
  curItem = *item;
  pIsLive = (!item->isVod && !item->isSeries);
  snprintf(curTitle, sizeof curTitle, "%s", item->title[0] ? item->title : "OpenTV");
  snprintf(curSub, sizeof curSub, "%s", item->category);

  clear_season_eps();
  pux_seek_reset(&seekAccel);
  debSeekActive = 0;
  debSeekTarget = 0.0;
  debSeekCommitAt = 0;
  pux_next_ep_reset(&nextEp);
  nextEpRemain = 0;
  if (pIsLive && source && count > 0) {
    lineup_build(&liveLineup, source, indices, count, idx);
  } else {
    lineup_clear(&liveLineup);
  }

  streamIdx = item->activeStreamIdx;
  subPos = -1;
  if (streamIdx < 0 || streamIdx >= item->nstreams) streamIdx = 0;
  if (pIsLive && item->nstreams > 1) {
    int memIdx = stream_mem_get(&streamMem, current_channel_key(item), item->nstreams, SDL_GetTicks());
    if (memIdx >= 0) streamIdx = memIdx;
  }
  recovery_reset(&recovery, pIsLive, item->nstreams, streamIdx, SDL_GetTicks());
  const char *u = (item->nstreams > 0 && item->streams[streamIdx].url[0])
    ? item->streams[streamIdx].url : item->streamUrl;
  if (!u || !*u) {
    toast("No playable stream URL", 2500, "ERROR");
    return;
  }

  pOpen = 1;
  panelMode = 0;
  osdRow = 0;
  dockIdx = 1;
  speedIdx = 2;
  numLen = 0;
  numBuf[0] = 0;
  video_set_rate(1.0f);
  aspectMode = 0;
  if (pIsLive) {
    const char *am = store_get("live_aspect", "auto");
    aspectMode = !strcmp(am, "fill") ? 1 : !strcmp(am, "zoom") ? 2 : 0;
  }
  video_set_aspect(aspectMode);
  liveHudFocus = 0;
  liveBtnIdx = 0;
  start_stream(u, pIsLive);
  if (pIsLive) lh_record_recent(&curItem, curUrl);
  show_osd(4.0f);
  sound_quiet(1);
}

void player_play_item(const OtvItem *item, const OtvItem *lineup, int lineupCount, int idx) {
  play_item_internal(item, lineup, NULL, lineupCount, idx);
}

void player_play_indexed(const OtvItem *item, const OtvItem *source, const int *indices, int count, int pos) {
  play_item_internal(item, source, indices, count, pos);
}

static int returnToDetail = 0;
static OtvItem cwDetailItem;

void player_play_item_at(const OtvItem *item, const OtvItem *lineup, int lineupCount, int lineupIdx, double startSec) {
  returnToDetail = 0;
  pendingSeekSec = (!item) ? 0.0 : startSec;
  player_play_item(item, lineup, lineupCount, lineupIdx);
}

void player_play_from_cw(const OtvItem *item, double startSec) {
  if (!item) return;
  returnToDetail = 1;
  cwDetailItem = *item;
  pendingSeekSec = startSec;
  player_play_item(item, NULL, 0, 0);
}

static void sanitize_next_ep_field(const char *src, char *dst, size_t cap, int stripTabs) {
  if (!dst || cap == 0) return;
  size_t j = 0;
  if (src) {
    for (size_t i = 0; src[i] && j + 1 < cap; i++) {
      char c = src[i];
      if (c == '\r' || c == '\n') {
        if (stripTabs) c = ' ';
        else continue;
      } else if (stripTabs && c == '\t') {
        c = ' ';
      }
      dst[j++] = c;
    }
  }
  dst[j] = 0;
}

static void apply_next_ep_launch_params(const StreamCandidate *sc) {
  static char hdrBuf[OTV_PROXY_HEADER_MAX * 336];
  hdrBuf[0] = 0;
  if (sc && sc->nProxyHeaders > 0) {
    size_t pos = 0;
    int lim = sc->nProxyHeaders < OTV_PROXY_HEADER_MAX ? sc->nProxyHeaders : OTV_PROXY_HEADER_MAX;
    for (int i = 0; i < lim; i++) {
      char k[64], v[256];
      sanitize_next_ep_field(sc->proxyHeaders[i].key, k, sizeof k, 0);
      sanitize_next_ep_field(sc->proxyHeaders[i].val, v, sizeof v, 0);
      if (!k[0] || !v[0]) continue;
      int n = snprintf(hdrBuf + pos, sizeof hdrBuf - pos, "%s: %s\n", k, v);
      if (n <= 0 || (size_t)n >= sizeof hdrBuf - pos) break;
      pos += (size_t)n;
    }
  }
  video_set_proxy_headers(hdrBuf);

  static char subsBuf[OTV_SUB_MAX * (OTV_URL_MAX + 160)];
  subsBuf[0] = 0;
  if (sc && sc->nsubs > 0) {
    size_t pos = 0;
    int lim = sc->nsubs < OTV_SUB_MAX ? sc->nsubs : OTV_SUB_MAX;
    for (int i = 0; i < lim; i++) {
      char id[64], url[OTV_URL_MAX], lang[16], label[64];
      sanitize_next_ep_field(sc->subs[i].id, id, sizeof id, 1);
      sanitize_next_ep_field(sc->subs[i].url, url, sizeof url, 1);
      sanitize_next_ep_field(sc->subs[i].lang, lang, sizeof lang, 1);
      sanitize_next_ep_field(sc->subs[i].label, label, sizeof label, 1);
      if (!url[0]) continue;
      int n = snprintf(subsBuf + pos, sizeof subsBuf - pos, "%s\t%s\t%s\t%s\n", id, url, lang, label);
      if (n <= 0 || (size_t)n >= sizeof subsBuf - pos) break;
      pos += (size_t)n;
    }
  }
  video_set_ext_subs(subsBuf);
}

static void launch_episode_stream(const OtvEpisode *ep, const char *url, const char *watchKey) {
  memset(&curItem, 0, sizeof curItem);
  curItem.isSeries = 1;
  curItem.isVod = 1;
  curItem.seriesId = curSeriesId;
  snprintf(curItem.title, sizeof curItem.title, "%s - S%02dE%02d",
           curSeriesTitle[0] ? curSeriesTitle : "Series", ep->season, ep->epNum);
  if (curSeriesPoster[0]) snprintf(curItem.logo, sizeof curItem.logo, "%s", curSeriesPoster);
  snprintf(curItem.streamUrl, sizeof curItem.streamUrl, "%s", url);
  snprintf(curItem.streams[0].url, sizeof curItem.streams[0].url, "%s", url);
  curItem.nstreams = 1;
  curItem.activeStreamIdx = 0;
  snprintf(curEpWatchKey, sizeof curEpWatchKey, "%s", watchKey ? watchKey : "");
  pendingSeekSec = 0.0;
  pIsLive = 0;
  lineup_clear(&liveLineup);
  streamIdx = 0;
  subPos = -1;
  pux_seek_reset(&seekAccel);
  debSeekActive = 0;
  debSeekTarget = 0.0;
  debSeekCommitAt = 0;
  pux_next_ep_reset(&nextEp);
  nextEpRemain = 0;
  snprintf(curTitle, sizeof curTitle, "%s", curSeriesTitle[0] ? curSeriesTitle : "Series");
  snprintf(curSub, sizeof curSub, "S%02d E%02d - %s", ep->season, ep->epNum, ep->title);
  pOpen = 1;
  panelMode = 0;
  osdRow = 0;
  dockIdx = 1;
  speedIdx = 2;
  numLen = 0;
  numBuf[0] = 0;
  video_set_rate(1.0f);
  recovery_reset(&recovery, 0, 1, 0, SDL_GetTicks());
  start_stream(url, 0);
  show_osd(4.0f);
  sound_quiet(1);
}

static void on_next_ep_streams(const StreamCandidate *list, int count, int pending, void *ud) {
  if ((unsigned)(uintptr_t)ud != nextEpStreamGen || !nextEpFetching || nextEpLaunched) return;
  if (!seasonEps || seasonEpIdx < 0 || seasonEpIdx >= seasonEpCount) {
    nextEpFetching = 0;
    return;
  }

  int pick = -1;
  int matchedBinge = 0;
  if (list && count > 0) {
    if (curBingeGroup[0]) {
      for (int i = 0; i < count; i++) {
        if (list[i].url[0] && list[i].bingeGroup[0] &&
            strcmp(list[i].bingeGroup, curBingeGroup) == 0) {
          pick = i;
          matchedBinge = 1;
          break;
        }
      }
    }
    if (pick < 0 && pending <= 0) {
      for (int i = 0; i < count; i++) {
        if (list[i].url[0]) { pick = i; break; }
      }
    }
  }

  if (pick >= 0) {
    const StreamCandidate *sc = &list[pick];
    const OtvEpisode *ep = &seasonEps[seasonEpIdx];
    nextEpLaunched = 1;
    nextEpFetching = 0;
    if (pending > 0) streams_cancel();
    if (sc->bingeGroup[0]) snprintf(curBingeGroup, sizeof curBingeGroup, "%s", sc->bingeGroup);
    apply_next_ep_launch_params(sc);
    launch_episode_stream(ep, sc->url, ep->streamUrl);
    char msg[96];
    snprintf(msg, sizeof msg, matchedBinge ? "Playing S%02dE%02d (matched)" : "Playing S%02dE%02d...",
             ep->season, ep->epNum);
    toast(msg, 2200, "SERIES");
    return;
  }

  if (pending <= 0) {
    nextEpFetching = 0;
    toast("No stream found \xe2\x80\x94 pick manually", 2600, "SERIES");
    player_close();
  }
}

static void start_episode_at_idx(void) {
  if (!seasonEps || seasonEpIdx < 0 || seasonEpIdx >= seasonEpCount) return;
  const OtvEpisode *ep = &seasonEps[seasonEpIdx];
  if (!ep->streamUrl[0]) { toast("Missing episode URL", 2500, "ERROR"); return; }

  pux_next_ep_reset(&nextEp);
  nextEpRemain = 0;
  int isDirectUrl = (strncmp(ep->streamUrl, "http://", 7) == 0 ||
                     strncmp(ep->streamUrl, "https://", 8) == 0);
  if (curStremioId[0] && !isDirectUrl) {
    if (nextEpFetching) streams_cancel();
    nextEpFetching = 1;
    nextEpLaunched = 0;
    pOpen = 1;
    snprintf(curTitle, sizeof curTitle, "%s", curSeriesTitle[0] ? curSeriesTitle : "Series");
    snprintf(curSub, sizeof curSub, "S%02d E%02d - %s", ep->season, ep->epNum, ep->title);
    streams_fetch("series", curStremioId, ep->season, ep->epNum,
                  on_next_ep_streams, (void *)(uintptr_t)++nextEpStreamGen);
    toast("Finding next episode...", 2200, "SERIES");
    return;
  }

  launch_episode_stream(ep, ep->streamUrl, isDirectUrl ? ep->streamUrl : "");
}

void player_play_episode_list(const char *seriesTitle, const OtvEpisode *eps, int count, int idx, const char *posterUrl) {
  if (!eps || count <= 0 || idx < 0 || idx >= count || !eps[idx].streamUrl[0]) {
    toast("Missing episode URL", 2500, "ERROR");
    return;
  }
  char savedSid[128] = "", savedBg[128] = "";
  int hadArmed = stremioCtxArmed;
  if (hadArmed) {
    snprintf(savedSid, sizeof savedSid, "%s", curStremioId);
    snprintf(savedBg, sizeof savedBg, "%s", curBingeGroup);
  }
  clear_season_eps();
  if (hadArmed) {
    snprintf(curStremioId, sizeof curStremioId, "%s", savedSid);
    snprintf(curBingeGroup, sizeof curBingeGroup, "%s", savedBg);
  }
  OtvEpisode *copy = malloc((size_t)count * sizeof(OtvEpisode));
  if (!copy) {
    toast("Out of memory", 2500, "ERROR");
    return;
  }
  memcpy(copy, eps, (size_t)count * sizeof(OtvEpisode));
  seasonEps = copy;
  seasonEpCount = count;
  seasonEpIdx = idx;
  snprintf(curSeriesTitle, sizeof curSeriesTitle, "%s", seriesTitle ? seriesTitle : "Series");
  snprintf(curSeriesPoster, sizeof curSeriesPoster, "%s", posterUrl ? posterUrl : "");
  start_episode_at_idx();
}

void player_play_episode(const char *seriesTitle, const OtvEpisode *ep, const char *posterUrl) {
  if (!ep) return;
  player_play_episode_list(seriesTitle, ep, 1, 0, posterUrl);
}
static void save_progress(int force) {
  if (!pOpen || pIsLive || pendingSeekSec > 0.0) return;
  double pos = video_time(), dur = video_duration();
  if (!checkpoint_due(&checkpoint, SDL_GetTicks(), video_state(), pos, dur,
                      pIsLive, video_settling(), force)) return;
  cw_save(&curItem, curUrl, pos, dur);
  if (curItem.isSeries && dur > 60.0 && pos > dur * 0.94)
    ep_mark_watched(curEpWatchKey[0] ? curEpWatchKey : curUrl, 1);
  store_checkpoint();
}

void player_checkpoint(void) { save_progress(1); }

void player_close(void) {
  if (!pOpen) return;
  player_checkpoint();
  pendingSeekSec = 0.0;
  returnToDetail = 0;
  pOpen = 0;
  panelMode = 0;
  panelIdx = 0;
  panelScroll = 0;
  panelTrackCount = 0;
  osdVisible = 0;
  osdHideAt = 0;
  osdRow = 0;
  dockIdx = 1;
  liveHudFocus = 0;
  liveBtnIdx = 0;
  speedIdx = 2;
  aspectMode = 0;
  numLen = 0;
  numBuf[0] = 0;
  numExpireAt = 0;
  seekBadgeUntil = 0;
  seekBadgeTxt[0] = 0;
  curUrl[0] = 0;
  checkpoint = (PlaybackCheckpoint){0};
  tween_set(&osdAlpha, 0.0f);
  if (lastOsdOpenSent != 0) { video_set_osd_open(0); lastOsdOpenSent = 0; }
  video_unload();
  lineup_clear(&liveLineup);
  recovery_reset(&recovery, 0, 1, 0, 0);
  clear_season_eps();
  pux_seek_reset(&seekAccel);
  debSeekActive = 0;
  debSeekTarget = 0.0;
  debSeekCommitAt = 0;
  pux_next_ep_reset(&nextEp);
  pux_sleep_set(&sleepTimer, 0, 0);
  nextEpRemain = 0;
  sound_quiet(0);
}

int player_is_open(void) { return pOpen; }
int player_is_idle(void) { return pOpen && panelMode == 0 && !nextEp.active && !osdVisible && osdAlpha.v < 0.01f && video_state() == VID_PLAYING; }
int player_open(void) { return pOpen; }
int player_is_live_transparent(void) { return pOpen; }

static void zap_channel(int delta) {
  if (liveLineup.count <= 1) {
    show_osd(3.5f);
    return;
  }
  int nextPos = lineup_wrap(liveLineup.pos, liveLineup.count, delta);
  OtvItem nextItem;
  if (!lineup_load_item(&liveLineup, nextPos, &nextItem)) {
    show_osd(3.5f);
    return;
  }
  liveLineup.pos = nextPos;
  curItem = nextItem;
  streamIdx = curItem.activeStreamIdx;
  if (streamIdx < 0 || streamIdx >= curItem.nstreams) streamIdx = 0;
  if (curItem.nstreams > 1) {
    int memIdx = stream_mem_get(&streamMem, current_channel_key(&curItem), curItem.nstreams, SDL_GetTicks());
    if (memIdx >= 0) streamIdx = memIdx;
  }
  subPos = -1;
  snprintf(curTitle, sizeof curTitle, "%s", curItem.title);
  snprintf(curSub, sizeof curSub, "%s", curItem.category);
  recovery_reset(&recovery, 1, curItem.nstreams, streamIdx, SDL_GetTicks());
  const char *u = (curItem.nstreams > 0 && curItem.streams[streamIdx].url[0]) ? curItem.streams[streamIdx].url : curItem.streamUrl;
  start_stream(u, 1);
  lh_record_recent(&curItem, curUrl);
  show_osd(4.0f);
  sound_play(SND_TAB);
}

static void tune_channel_number(int num) {
  int idx = lineup_parse_number(liveLineup.count, num);
  if (idx < 0) {
    toast("Channel not found", 2000, "LIVE");
    return;
  }
  liveLineup.pos = idx;
  zap_channel(0);
}

static void open_audio_panel(void) {
  panelTrackCount = video_audio_tracks(panelTracks, 16);
  if (panelTrackCount <= 0) {
    toast("No audio tracks", 2000, "AUDIO");
    return;
  }
  int cur = video_audio_current();
  panelIdx = 0;
  for (int i = 0; i < panelTrackCount; i++) {
    if (panelTracks[i].idx == cur) { panelIdx = i; break; }
  }
  panelScroll = (panelIdx >= 6) ? panelIdx - 5 : 0;
  panelMode = 1;
  show_osd(10.0f);
}

static void open_subs_panel(void) {
  panelTrackCount = video_text_tracks(panelTracks, 16);
  panelIdx = 0;
  panelScroll = 0;
  panelMode = 2;
  show_osd(10.0f);
}

static void open_subs_lang_panel(void) {
  panelTrackCount = video_text_tracks(panelTracks, 16);
  panelIdx = (subPos >= 0 && subPos < panelTrackCount) ? (subPos + 1) : 0;
  panelScroll = (panelIdx >= 6) ? panelIdx - 5 : 0;
  panelMode = 4;
  show_osd(10.0f);
}

static int panel_row_count(void) {
  if (panelMode == 1) return panelTrackCount;
  if (panelMode == 2) return 4; /* Language + Size + Position + Style */
  if (panelMode == 4) return 1 + panelTrackCount; /* Off + subtitle tracks */
  return 0;
}

static void panel_apply_style_row(int styleRow) {
  if (styleRow == 0) {
    const char *nxt = track_next_sub_size(store_get("sub_size", "100"));
    store_set("sub_size", nxt);
  } else if (styleRow == 1) {
    const char *nxt = track_next_sub_pos(store_get("sub_pos", "9"));
    store_set("sub_pos", nxt);
  } else if (styleRow == 2) {
    const char *nxt = track_next_sub_style(store_get("sub_style", "white_outline"));
    store_set("sub_style", nxt);
  }
  sound_play(SND_TOGGLE);
}

static int panel_key(int k) {
  int total = panel_row_count();
  if (k == K_BACK || (panelMode == 4 && k == K_LEFT)) {
    if (panelMode == 4) {
      panelMode = 2;
      panelIdx = 0;
      panelScroll = 0;
      show_osd(10.0f);
      sound_play(SND_TAB);
      return 1;
    }
    panelMode = 0;
    show_osd(4.5f);
    sound_play(SND_TAB);
    return 1;
  }
  if (panelMode == 3) {
    if (k == K_BACK || k == K_OK || k == K_INFO || k == K_UP || k == K_DOWN || k == K_LEFT || k == K_RIGHT) {
      panelMode = 0;
      osdRow = 0;
      show_osd(4.5f);
      sound_play(SND_TAB);
      return 1;
    }
    return 1;
  }
  if (total <= 0) { panelMode = 0; return 1; }
  if (k == K_UP) {
    panelIdx = (panelIdx - 1 + total) % total;
    if (panelIdx < panelScroll) panelScroll = panelIdx;
    else if (panelIdx >= panelScroll + 7) panelScroll = panelIdx - 6;
    show_osd(10.0f);
    sound_focus();
    return 1;
  }
  if (k == K_DOWN) {
    panelIdx = (panelIdx + 1) % total;
    if (panelIdx < panelScroll) panelScroll = panelIdx;
    else if (panelIdx >= panelScroll + 7) panelScroll = panelIdx - 6;
    show_osd(10.0f);
    sound_focus();
    return 1;
  }
  if (panelMode == 2 && k == K_RIGHT && panelIdx == 0) {
    open_subs_lang_panel();
    sound_play(SND_TOGGLE);
    return 1;
  }
  if (panelMode == 2 && (k == K_LEFT || k == K_RIGHT) && panelIdx >= 1) {
    panel_apply_style_row(panelIdx - 1);
    show_osd(10.0f);
    return 1;
  }
  if (k == K_OK) {
    if (panelMode == 1 && panelIdx >= 0 && panelIdx < panelTrackCount) {
      const VidTrack *t = &panelTracks[panelIdx];
      video_select_audio(t->idx); /* preserves VideoPlane.java re-sync seek */
      char lfb[16], msg[128];
      snprintf(msg, sizeof msg, "Audio: %s", track_lang_name(t->lang, lfb, sizeof lfb));
      toast(msg, 2200, "AUDIO");
      panelMode = 0;
      show_osd(4.0f);
      sound_play(SND_TOGGLE);
    } else if (panelMode == 2) {
      if (panelIdx == 0) {
        open_subs_lang_panel();
        sound_play(SND_TOGGLE);
      } else {
        panel_apply_style_row(panelIdx - 1);
        show_osd(10.0f);
      }
    } else if (panelMode == 4) {
      if (panelIdx == 0) {
        subPos = -1;
        video_select_text(-1);
        toast("Subtitles: Off", 2000, "SUBS");
      } else if (panelIdx <= panelTrackCount) {
        subPos = panelIdx - 1;
        const VidTrack *t = &panelTracks[subPos];
        video_select_text(t->idx);
        char lfb[16], msg[128];
        snprintf(msg, sizeof msg, "Subs: %s%s", track_lang_name(t->lang, lfb, sizeof lfb),
                 track_is_forced(t) ? " (Forced)" : "");
        toast(msg, 2200, "SUBS");
      }
      panelMode = 0;
      show_osd(4.0f);
      sound_play(SND_TOGGLE);
    }
    return 1;
  }
  return 1;
}

static void draw_info_panel(void) {
  float pw = 480.0f, ph = 292.0f;
  float px = 64.0f, py = 64.0f;
  glass_draw(px, py, pw, ph, 22.0f, 0.94f, 0, 0, NULL);
  text_draw("Playback Info", px + 28.0f, py + 24.0f, 24, 700, OTV_CYAN, 0, 0, ALIGN_LEFT);
  text_draw("Back to close", px + pw - 28.0f, py + 29.0f, 15, 500, RGBA(148, 163, 184, 210), 0, 0, ALIGN_RIGHT);

  int vw = video_width(), vh = video_height();
  double fps = video_fps();
  char hdr[48] = "";
  video_hdr(hdr, sizeof hdr);
  double bufAhead = video_buffered_end() - video_time();
  if (bufAhead < 0) bufAhead = 0;

  char vRes[64] = "Unknown";
  if (vw > 0 && vh > 0) snprintf(vRes, sizeof vRes, "%dx%d", vw, vh);
  char vFps[32] = "Unknown";
  if (fps > 1.0) snprintf(vFps, sizeof vFps, "%.2f fps", fps);
  char vBuf[32];
  snprintf(vBuf, sizeof vBuf, "+%.0fs ahead", bufAhead);
  char vSpd[32];
  snprintf(vSpd, sizeof vSpd, "%.2gx", SPEEDS[speedIdx]);
  char vSlp[32] = "Off";
  int srem = pux_sleep_remaining_sec(&sleepTimer, SDL_GetTicks());
  if (srem > 0) snprintf(vSlp, sizeof vSlp, "%d:%02d left", srem / 60, srem % 60);

  const char *keys[5] = { "Resolution", "Frame Rate", "HDR / Color", "Buffer Ahead", "Speed / Sleep" };
  char vCombined[64];
  snprintf(vCombined, sizeof vCombined, "%s   ·   %s", vSpd, vSlp);
  const char *vals[5] = { vRes, vFps, hdr[0] ? hdr : "SDR", vBuf, vCombined };
  for (int i = 0; i < 5; i++) {
    float ry = py + 76.0f + i * 38.0f;
    text_draw(keys[i], px + 28.0f, ry, 18, 500, RGBA(148, 163, 184, 225), 0, 0, ALIGN_LEFT);
    text_draw(vals[i], px + pw - 28.0f, ry, 18, 700, RGB(241, 245, 249), 0, 0, ALIGN_RIGHT);
  }
}

static void draw_next_ep_card(void) {
  if (!nextEp.active || !seasonEps || seasonEpIdx + 1 >= seasonEpCount) return;
  const OtvEpisode *nx = &seasonEps[seasonEpIdx + 1];
  float cw = 480.0f, ch = 152.0f;
  float cx = SB_W - cw - 64.0f, cy = SB_H - ch - 290.0f;
  glass_draw(cx, cy, cw, ch, 20.0f, 0.95f, 0, 0, NULL);
  gfx_ring_out(cx, cy, cw, ch, 20.0f, 2.0f, RGBA(0, 229, 255, 130));
  gfx_ring(cx, cy, cw, ch, 20.0f, 1.0f, RGBA(255, 255, 255, 120));
  char hdr[64];
  snprintf(hdr, sizeof hdr, "UP NEXT   ·   S%02d E%02d", nx->season, nx->epNum);
  text_draw(hdr, cx + 26.0f, cy + 20.0f, 16, 800, OTV_CYAN, 0, 0, ALIGN_LEFT);
  text_draw(nx->title[0] ? nx->title : "Next Episode", cx + 26.0f, cy + 48.0f, 22, 700, RGB(255, 255, 255), 0, cw - 52.0f, ALIGN_LEFT);
  char sub[64];
  snprintf(sub, sizeof sub, "Playing in %ds   ·   OK: Play   ·   Back: Cancel", nextEpRemain);
  text_draw(sub, cx + 26.0f, cy + 92.0f, 16, 600, RGBA(203, 213, 225, 230), 0, cw - 52.0f, ALIGN_LEFT);
  float pct = clampf(1.0f - (float)nextEpRemain / 10.0f, 0.0f, 1.0f);
  gfx_rrect(cx + 26.0f, cy + 124.0f, cw - 52.0f, 6.0f, 3.0f, RGBA(255, 255, 255, 36));
  gfx_rrect(cx + 26.0f, cy + 124.0f, (cw - 52.0f) * pct, 6.0f, 3.0f, OTV_CYAN);
}

static void draw_track_panel(void) {
  if (panelMode == 3) { draw_info_panel(); return; }
  if (panelMode == 0) return;
  int total = panel_row_count();
  if (total <= 0) return;

  float pw = 560.0f;
  float px = SB_W - pw - 64.0f;
  int vis = total < 7 ? total : 7;
  float py = 128.0f;
  float ph = 92.0f + vis * 68.0f + 26.0f;

  glass_draw(px, py, pw, ph, 24.0f, 0.96f, 0, 0, NULL);
  text_draw(panelMode == 1 ? "Audio Tracks" : (panelMode == 4 ? "Subtitle Languages" : "Subtitles & Style"),
            px + 30.0f, py + 26.0f, 26, 700, OTV_CYAN, 0, 0, ALIGN_LEFT);
  text_draw("Back to close", px + pw - 30.0f, py + 32.0f, 16, 500, RGBA(148, 163, 184, 210), 0, 0, ALIGN_RIGHT);

  int curAudio = (panelMode == 1) ? video_audio_current() : -1;
  for (int v = 0; v < vis; v++) {
    int idx = panelScroll + v;
    if (idx >= total) break;
    float ry = py + 84.0f + v * 68.0f;
    int foc = (idx == panelIdx);

    char left[160] = "";
    char right[96] = "";
    int active = 0;
    int isForced = 0;
    int isUnsup = 0;

    if (panelMode == 1) {
      const VidTrack *t = &panelTracks[idx];
      char lfb[16];
      snprintf(left, sizeof left, "%s", track_lang_name(t->lang, lfb, sizeof lfb));
      int plays = video_audio_plays(t->idx);
      isUnsup = (plays == 0);
      track_format_audio_detail(t, plays, right, sizeof right);
      active = (t->idx == curAudio);
    } else if (panelMode == 2) {
      if (idx == 0) {
        snprintf(left, sizeof left, "Language");
        if (subPos >= 0 && subPos < panelTrackCount) {
          char lfb[16];
          const VidTrack *t = &panelTracks[subPos];
          snprintf(right, sizeof right, "%s%s  >", track_lang_name(t->lang, lfb, sizeof lfb),
                   track_is_forced(t) ? " (Forced)" : "");
        } else {
          snprintf(right, sizeof right, "Off  >");
        }
      } else if (idx == 1) {
        snprintf(left, sizeof left, "Subtitle Size");
        snprintf(right, sizeof right, "%s%%", store_get("sub_size", "100"));
      } else if (idx == 2) {
        snprintf(left, sizeof left, "Subtitle Position");
        const char *pv = store_get("sub_pos", "9");
        snprintf(right, sizeof right, "%s", !strcmp(pv, "6") ? "Low (6%)" : !strcmp(pv, "14") ? "High (14%)" : "Default (9%)");
      } else {
        snprintf(left, sizeof left, "Subtitle Style");
        snprintf(right, sizeof right, "%s", track_style_label(store_get("sub_style", "white_outline")));
      }
    } else if (panelMode == 4) {
      if (idx == 0) {
        snprintf(left, sizeof left, "Off");
        active = (subPos < 0);
      } else if (idx <= panelTrackCount) {
        const VidTrack *t = &panelTracks[idx - 1];
        char lfb[16];
        snprintf(left, sizeof left, "%s", track_lang_name(t->lang, lfb, sizeof lfb));
        isForced = track_is_forced(t);
        track_format_sub_detail(t, right, sizeof right);
        active = (subPos == idx - 1);
      }
    }

    uint32_t bg = foc ? RGBA(12, 34, 46, 242) : (active ? RGBA(0, 229, 255, 28) : RGBA(20, 26, 40, 190));
    uint32_t bd = foc ? OTV_CYAN : (active ? RGBA(0, 229, 255, 165) : RGBA(255, 255, 255, 22));
    if (foc) gfx_ring_out(px + 24.0f, ry, pw - 48.0f, 58.0f, 14.0f, 2.5f, RGBA(0, 229, 255, 120));
    gfx_rrect(px + 24.0f, ry, pw - 48.0f, 58.0f, 14.0f, bg);
    gfx_ring(px + 24.0f, ry, pw - 48.0f, 58.0f, 14.0f, foc ? 2.5f : 1.0f, bd);
    if (foc) gfx_ring(px + 26.0f, ry + 2.0f, pw - 52.0f, 54.0f, 12.0f, 1.2f, OTV_WHITE_EDGE);

    char label[200];
    if (active) snprintf(label, sizeof label, "\xe2\x9c\x93  %s", left);
    else snprintf(label, sizeof label, "%s", left);
    text_draw(label, px + 44.0f, ry + 16.0f, 20, active || foc ? 700 : 600,
              foc ? RGB(255, 255, 255) : (active ? OTV_CYAN : RGB(226, 232, 240)), 0, 260.0f, ALIGN_LEFT);
    if (right[0]) {
      uint32_t rcol = isUnsup ? RGB(248, 113, 113) : (isForced ? RGB(245, 197, 24) : RGBA(203, 213, 225, 225));
      text_draw(right, px + pw - 44.0f, ry + 18.0f, 17, 600, rcol, 0, 240.0f, ALIGN_RIGHT);
    }
  }
}

static void run_dock_action(int idx) {
  double t = video_time();
  VidState st = video_state();
  switch (idx) {
    case 0:
      video_seek(t > 10.0 ? t - 10.0 : 0.0);
      show_osd(4.0f);
      break;
    case 1:
      if (st == VID_PAUSED) video_play();
      else video_pause();
      show_osd(4.0f);
      break;
    case 2:
      video_seek(t + 10.0);
      show_osd(4.0f);
      break;
    case 3:
      speedIdx = (speedIdx + 1) % 6;
      video_set_rate(SPEEDS[speedIdx]);
      show_osd(4.0f);
      break;
    case 4:
      open_audio_panel();
      break;
    case 5:
      open_subs_panel();
      break;
    case 6:
      panelMode = (panelMode == 3) ? 0 : 3;
      show_osd(10.0f);
      break;
    case 7: {
      int nm = pux_sleep_next_minutes(sleepTimer.minutes);
      pux_sleep_set(&sleepTimer, nm, SDL_GetTicks());
      char msg[64];
      if (nm > 0) snprintf(msg, sizeof msg, "Sleep timer: %d min", nm);
      else snprintf(msg, sizeof msg, "Sleep timer: Off");
      toast(msg, 2200, "SLEEP");
      show_osd(4.5f);
      break;
    }
    case 8:
      pendingSeekSec = 0.0;
      pux_seek_reset(&seekAccel);
  debSeekActive = 0;
  debSeekTarget = 0.0;
  debSeekCommitAt = 0;
      pux_next_ep_reset(&nextEp);
      recovery_reset(&recovery, 0, curItem.nstreams, streamIdx, SDL_GetTicks());
      video_seek(0.0);
      video_play();
      show_osd(4.0f);
      toast("Restarted", 1800, "VOD");
      break;
    case 9:
      plat_play_external(curUrl, curTitle);
      player_close();
      break;    default:
      break;
  }
  sound_play(SND_TOGGLE);
}

void player_text(const char *utf8) {
  if (!pOpen || !pIsLive || !utf8) return;
  if (utf8[0] >= '0' && utf8[0] <= '9' && numLen < 6) {
    numBuf[numLen++] = utf8[0];
    numBuf[numLen] = 0;
    numExpireAt = app_now() + 1.4;
    show_osd(3.5f);
  }
}

int player_key(int k) {
  if (!pOpen) return 0;
  if (panelMode != 0) return panel_key(k);

  if (k == K_BACK) {
    if (nextEp.active) {
      pux_next_ep_dismiss(&nextEp);
      sound_play(SND_TAB);
      return 1;
    }
    if (!pIsLive && osdVisible && osdRow == 1) {
      osdRow = 0;
      hide_osd();
      return 1;
    }
    int goDet = returnToDetail;
    OtvItem detIt = cwDetailItem;
    returnToDetail = 0;
    player_close();
    if (goDet) app_go(SCR_DETAIL, &detIt, 0);
    sound_play(SND_TAB);
    return 1;
  }

  if (pIsLive) {
    int nLiveBtns = (curItem.nstreams > 1) ? 3 : 2;
    if (k == K_CH_UP) { liveHudFocus = 0; zap_channel(-1); return 1; }
    if (k == K_CH_DOWN) { liveHudFocus = 0; zap_channel(1); return 1; }
    if (k == K_INFO || k == K_RED || k == K_GREEN) { cycle_aspect(); return 1; }
    if (k == K_YELLOW) {
      int fav = lh_toggle_fav(&curItem, curUrl);
      toast(fav ? "Added to Favourites" : "Removed from Favourites", 2000, "FAV");
      show_osd(4.0f);
      sound_play(SND_TOGGLE);
      return 1;
    }
    if (liveHudFocus && osdVisible) {
      if (k == K_LEFT) {
        if (liveBtnIdx > 0) liveBtnIdx--;
        show_osd(5.0f);
        sound_focus();
        return 1;
      }
      if (k == K_RIGHT) {
        if (liveBtnIdx + 1 < nLiveBtns) liveBtnIdx++;
        show_osd(5.0f);
        sound_focus();
        return 1;
      }
      if (k == K_UP) {
        liveHudFocus = 0;
        show_osd(4.0f);
        sound_focus();
        return 1;
      }
      if (k == K_DOWN) {
        liveHudFocus = 0;
        hide_osd();
        return 1;
      }
      if (k == K_OK) {
        if (liveBtnIdx == 0) {
          int fav = lh_toggle_fav(&curItem, curUrl);
          toast(fav ? "Added to Favourites" : "Removed from Favourites", 2000, "FAV");
          sound_play(SND_TOGGLE);
        } else if (liveBtnIdx == 1) {
          cycle_aspect();
          sound_play(SND_TOGGLE);
        } else if (liveBtnIdx == 2 && curItem.nstreams > 1) {
          streamIdx = (streamIdx + 1) % curItem.nstreams;
          recovery_reset(&recovery, 1, curItem.nstreams, streamIdx, SDL_GetTicks());
          start_stream(curItem.streams[streamIdx].url, 1);
          char msg[64];
          snprintf(msg, sizeof msg, "Stream %d of %d", streamIdx + 1, curItem.nstreams);
          toast(msg, 2200, "LIVE");
          sound_play(SND_TAB);
        }
        show_osd(5.0f);
        return 1;
      }
    }
    if (k == K_UP) { zap_channel(-1); return 1; }
    if (k == K_DOWN) {
      if (osdVisible) {
        liveHudFocus = 1;
        if (liveBtnIdx >= nLiveBtns) liveBtnIdx = 0;
        show_osd(5.5f);
        sound_focus();
      } else {
        zap_channel(1);
      }
      return 1;
    }
    if (k == K_LEFT || k == K_RIGHT) {
      liveHudFocus = 1;
      if (liveBtnIdx >= nLiveBtns) liveBtnIdx = 0;
      show_osd(5.5f);
      sound_focus();
      return 1;
    }
    if (k == K_OK) {
      if (numLen > 0) {
        int n = atoi(numBuf);
        numLen = 0;
        numBuf[0] = 0;
        tune_channel_number(n);
      } else if (osdVisible) {
        liveHudFocus = 1;
        if (liveBtnIdx >= nLiveBtns) liveBtnIdx = 0;
        show_osd(5.5f);
        sound_focus();
      } else {
        liveHudFocus = 1;
        liveBtnIdx = 0;
        show_osd(5.5f);
      }
      return 1;
    }
    if (k == K_PLAY || k == K_PAUSE || k == K_PLAYPAUSE) {
      if (video_state() == VID_PAUSED) video_live_rejoin();
      else video_pause();
      show_osd(4.0f);
      return 1;
    }
    return 1;
  }

  /* VOD Controls */
  if (k == K_OK && video_state() == VID_ERROR) {
    plat_play_external(curUrl, curTitle);
    player_close();
    return 1;
  }
  if (k == K_INFO) {
    panelMode = (panelMode == 3) ? 0 : 3;
    show_osd(10.0f);
    sound_play(SND_TAB);
    return 1;
  }
  if (k == K_PLAYPAUSE || k == K_PLAY || k == K_PAUSE) {
    if (video_state() == VID_PAUSED) video_play();
    else video_pause();
    show_osd(4.5f);
    return 1;
  }

  if (osdRow == 1) {
    if (k == K_LEFT) {
      if (dockIdx > 0) dockIdx--;
      show_osd(5.0f);
      sound_focus();
      return 1;
    }
    if (k == K_RIGHT) {
      if (dockIdx < 9) dockIdx++;
      show_osd(5.0f);
      sound_focus();
      return 1;
    }
    if (k == K_UP) {
      osdRow = 0;
      show_osd(4.5f);
      sound_focus();
      return 1;
    }
    if (k == K_DOWN) {
      osdRow = 0;
      hide_osd();
      return 1;
    }
    if (k == K_OK) {
      run_dock_action(dockIdx);
      return 1;
    }
    return 1;
  }

  /* osdRow == 0 (Seek bar & quick playback) */
  if (k == K_UP) {
    osdRow = 0;
    show_osd(5.0f);
    sound_focus();
    return 1;
  }
  if (k == K_DOWN) {
    if (!osdVisible) {
      osdRow = 0;
      show_osd(5.0f);
      sound_focus();
      return 1;
    }
    osdRow = 1;
    show_osd(5.0f);
    sound_focus();
    return 1;
  }
  if (k == K_LEFT || k == K_RIGHT) {
    int dir = (k == K_LEFT) ? -1 : 1;
    int stepSec = 0;
    double basePos = debSeekActive ? debSeekTarget : video_time();
    double target = pux_seek_compute(&seekAccel, dir, basePos, video_duration(), SDL_GetTicks(), &stepSec);
    debSeekActive = 1;
    debSeekTarget = target;
    debSeekCommitAt = SDL_GetTicks() + 350u;
    if (stepSec >= 60 || stepSec <= -60) {
      snprintf(seekBadgeTxt, sizeof seekBadgeTxt, "%s%dm", stepSec > 0 ? "+" : "-", (stepSec > 0 ? stepSec : -stepSec) / 60);
    } else {
      snprintf(seekBadgeTxt, sizeof seekBadgeTxt, "%s%ds", stepSec > 0 ? "+" : "", stepSec);
    }
    seekBadgeUntil = app_now() + 1.4;
    show_osd(4.0f);
    return 1;
  }
  if (k == K_OK) {
    if (!nextEpFetching && nextEp.active && seasonEps && seasonEpIdx + 1 < seasonEpCount) {
      seasonEpIdx++;
      start_episode_at_idx();
      sound_play(SND_PLAY);
      return 1;
    }
    if (!osdVisible) {
      show_osd(4.5f);
    } else {
      if (video_state() == VID_PAUSED) video_play();
      else video_pause();
      show_osd(4.5f);
    }
    return 1;
  }
  return 1;
}

void player_tick(float dt) {
  if (!pOpen) return;
  tween_tick(&osdAlpha, dt);

  if (debSeekActive && (int32_t)(SDL_GetTicks() - debSeekCommitAt) >= 0) {
    debSeekActive = 0;
    video_seek(debSeekTarget);
  }

  if (pendingSeekSec > 0.0 && video_state() == VID_PLAYING) {
    video_seek(pendingSeekSec);
    pendingSeekSec = 0.0;
  }

  save_progress(0);

  /* Optional sleep timer expiration */
  if (pux_sleep_tick(&sleepTimer, SDL_GetTicks())) {
    toast("Sleep timer ended", 3000, "SLEEP");
    player_close();
    return;
  }

  /* Next episode countdown for series */
  if (!pIsLive && !nextEpFetching && seasonEps && seasonEpIdx + 1 < seasonEpCount) {
    VidState nst = video_state();
    if (pux_next_ep_tick(&nextEp, 1, 0, nst == VID_PAUSED, nst == VID_ENDED,
                         video_time(), video_duration(), SDL_GetTicks(), &nextEpRemain)) {
      seasonEpIdx++;
      start_episode_at_idx();
      return;
    }
  }

  /* Bounded stream recovery: stall/buffering detection, reconnects, backups & stream memory */
  {
    uint32_t nowMs = SDL_GetTicks();
    VidState rst = video_state();
    int nextIdx = streamIdx;
    recovery_note_buffer(&recovery, video_buffered_end(), nowMs);
    RecoveryAction act = recovery_tick(&recovery, rst, video_time(), video_settling(), nowMs, &nextIdx);
    if (act == SR_HEALTHY) {
      if (pIsLive && curItem.nstreams > 1) {
        stream_mem_put(&streamMem, current_channel_key(&curItem), streamIdx, nowMs);
      }
    } else if (act == SR_NEXT_STREAM && nextIdx >= 0 && nextIdx < curItem.nstreams && curItem.streams[nextIdx].url[0]) {
      streamIdx = nextIdx;
      if (!pIsLive && pendingSeekSec <= 0.0 && recovery.lastGoodVodPos >= 1.0) {
        pendingSeekSec = recovery.lastGoodVodPos;
      }
      start_stream(curItem.streams[streamIdx].url, pIsLive);
      toast(rst == VID_ERROR ? "Stream failed, switching backup..." : "Stream stalled, switching backup...", 2500, "FAILOVER");
    } else if (act == SR_RECONNECT && curUrl[0]) {
      if (!pIsLive && pendingSeekSec <= 0.0 && recovery.lastGoodVodPos >= 1.0) {
        pendingSeekSec = recovery.lastGoodVodPos;
      }
      start_stream(curUrl, pIsLive);
      toast(pIsLive ? "Stream stalled, reconnecting..." : "Reconnecting playback...", 2500, "RETRY");
    } else if (act == SR_EXHAUSTED) {
      if (pIsLive && curItem.nstreams > 1) {
        stream_mem_drop(&streamMem, current_channel_key(&curItem));
      }
      toast(pIsLive ? "Stream unavailable — try another channel" : "Playback stalled — press OK for VLC", 3500, "ERROR");
    }
  }

  /* Auto-tune channel number buffer */
  if (pIsLive && numLen > 0 && app_now() >= numExpireAt) {
    int n = atoi(numBuf);
    numLen = 0;
    numBuf[0] = 0;
    tune_channel_number(n);
  }

  /* Keep Android SubtitleView clipped cleanly above the bottom seek bar when OSD is open */
  {
    int osdOpenNow = (!pIsLive && panelMode == 0 && (osdVisible || osdAlpha.v > 0.12f)) ? 1 : 0;
    if (osdOpenNow != lastOsdOpenSent) {
      lastOsdOpenSent = osdOpenNow;
      video_set_osd_open(osdOpenNow);
    }
  }

  /* Auto-hide OSD when playing */
  VidState st = video_state();
  if (osdVisible && panelMode == 0 && st == VID_PLAYING && app_now() >= osdHideAt) {
    osdRow = 0;
    hide_osd();
  }
}

void player_draw(void) {
  if (!pOpen) return;

  VidState st = video_state();

  /* Top-right channel number entry badge */
  if (pIsLive && numLen > 0) {
    glass_draw(SB_W - 240.0f, 54.0f, 160.0f, 76.0f, 18.0f, 0.92f, 0, 0, NULL);
    text_draw(numBuf, SB_W - 160.0f, 70.0f, 38, 800, OTV_CYAN, 2.0f, 0, ALIGN_CENTER);
  }

  /* Center loading / buffering / error indicator */
  if (nextEpFetching) {
    glass_draw(SB_W * 0.5f - 210.0f, SB_H * 0.5f - 42.0f, 420.0f, 84.0f, 22.0f, 0.88f, 0, 0, NULL);
    text_draw("Finding next episode...", SB_W * 0.5f, SB_H * 0.5f - 16.0f,
              25, 600, OTV_CYAN, 0, 0, ALIGN_CENTER);
  } else if (st == VID_LOADING || st == VID_BUFFERING) {
    glass_draw(SB_W * 0.5f - 170.0f, SB_H * 0.5f - 42.0f, 340.0f, 84.0f, 22.0f, 0.86f, 0, 0, NULL);
    text_draw(st == VID_LOADING ? "Connecting..." : "Buffering...", SB_W * 0.5f, SB_H * 0.5f - 16.0f,
              26, 600, RGB(241, 245, 249), 0, 0, ALIGN_CENTER);
  } else if (st == VID_ERROR) {
    glass_draw(SB_W * 0.5f - 260.0f, SB_H * 0.5f - 54.0f, 520.0f, 108.0f, 22.0f, 0.92f, 0, 0, NULL);
    const char *err = video_error();
    text_draw(err && *err ? err : "Playback error", SB_W * 0.5f, SB_H * 0.5f - 28.0f,
              24, 700, RGB(248, 113, 113), 0, 480.0f, ALIGN_CENTER);
    text_draw(!pIsLive ? "Press OK to Open in VLC  |  Back to Exit" : "Press Back or switch stream",
              SB_W * 0.5f, SB_H * 0.5f + 10.0f,
              18, 500, RGBA(203, 213, 225, 220), 0, 0, ALIGN_CENTER);
  }

  draw_next_ep_card();
  if (panelMode != 0) { draw_track_panel(); return; }
  float a = osdAlpha.v;
  if (a < 0.01f) return;

  gfx_opacity_push(a);

  /* Soft Stremio-Origin style bottom gradient scrim (transparent, never hides the video in a box) */
  gfx_rrect_v(0, SB_H - 420.0f, SB_W, 210.0f, 0.0f, RGBA(0, 0, 0, 0), RGBA(6, 8, 14, 140));
  gfx_rrect_v(0, SB_H - 210.0f, SB_W, 210.0f, 0.0f, RGBA(6, 8, 14, 140), RGBA(6, 8, 14, 228));

  if (pIsLive) {
    /* Sleek transparent floating Live TV HUD (100% D-pad + OK operable) */
    float bx = 84.0f;
    float bw = SB_W - 168.0f;
    float ly = SB_H - 182.0f;

    /* Pulsing LIVE badge */
    gfx_rrect(bx, ly + 6.0f, 84.0f, 32.0f, 16.0f, RGB(220, 38, 38));
    text_draw("LIVE", bx + 42.0f, ly + 12.0f, 17, 800, RGB(255, 255, 255), 1.0f, 0, ALIGN_CENTER);

    char titleLine[300];
    int isFav = lh_is_fav(curUrl);
    if (liveLineup.count > 0) snprintf(titleLine, sizeof titleLine, "%s%d / %d  %s", isFav ? "\xe2\x98\x85 " : "", liveLineup.pos + 1, liveLineup.count, curTitle);
    else snprintf(titleLine, sizeof titleLine, "%s%s", isFav ? "\xe2\x98\x85 " : "", curTitle);
    text_draw(titleLine, bx + 102.0f, ly + 1.0f, 34, 700, RGB(255, 255, 255), 0, bw - 220.0f, ALIGN_LEFT);
    if (curSub[0]) {
      text_draw(curSub, bx + 102.0f, ly + 46.0f, 19, 500, RGBA(203, 213, 225, 210), 0, bw - 220.0f, ALIGN_LEFT);
    }

    /* Selectable pill buttons directly on the transparent gradient */
    char favLbl[32], aspLbl[32], stLbl[32];
    snprintf(favLbl, sizeof favLbl, "%s", isFav ? "\xe2\x98\x85 Favourited" : "\xe2\x98\x86 Favourite");
    snprintf(aspLbl, sizeof aspLbl, "Aspect: %s", ASPECT_NAMES[aspectMode]);
    snprintf(stLbl, sizeof stLbl, "Stream %d/%d", streamIdx + 1, curItem.nstreams);
    const char *lBtns[3] = { favLbl, aspLbl, stLbl };
    int nLiveBtns = (curItem.nstreams > 1) ? 3 : 2;
    float btnX = bx, btnY = SB_H - 96.0f, btnH = 48.0f;
    for (int i = 0; i < nLiveBtns; i++) {
      float btw = text_width(lBtns[i], 19, 700, 0) + 40.0f;
      int foc = (liveHudFocus && liveBtnIdx == i);
      if (foc) {
        draw_focus_pill(btnX, btnY, btw, btnH, 24.0f);
        text_draw(lBtns[i], btnX + btw * 0.5f, btnY + 12.0f, 19, 700, OTV_INK, 0, 0, ALIGN_CENTER);
      } else {
        lglass_shell(btnX, btnY, btw, btnH, 24.0f, RGBA(14, 18, 28, 130), 0.9f);
        uint32_t tc = (i == 0 && isFav) ? RGB(245, 197, 24) : RGB(241, 245, 249);
        text_draw(lBtns[i], btnX + btw * 0.5f, btnY + 12.0f, 19, 600, tc, 0, 0, ALIGN_CENTER);
      }
      btnX += btw + 14.0f;
    }
    text_draw("Up/Down: Channel  ·  Back: Exit", bx + bw, btnY + 14.0f, 17, 500, RGBA(203, 213, 225, 180), 0, 0, ALIGN_RIGHT);
  } else {
    /* Sleek transparent floating VOD / Series OSD (Stremio Origin style — zero opaque slab) */
    float bx = 84.0f;
    float bw = SB_W - 168.0f;
    float titleY = SB_H - 224.0f;

    text_draw(curTitle, bx, titleY, 36, 800, RGB(255, 255, 255), 0, bw, ALIGN_LEFT);
    if (curSub[0]) {
      text_draw(curSub, bx, titleY + 46.0f, 20, 500, RGBA(226, 232, 240, 205), 0, bw, ALIGN_LEFT);
    }

    /* Slim floating timeline bar */
    double pos = debSeekActive ? debSeekTarget : video_time();
    double dur = video_duration();
    double buf = video_buffered_end();
    float by = SB_H - 132.0f, bh = 8.0f;
    gfx_rrect(bx, by, bw, bh, 4.0f, RGBA(255, 255, 255, 42));
    if (dur > 0.5) {
      float bk = clampf((float)(buf / dur), 0.0f, 1.0f);
      float pk = clampf((float)(pos / dur), 0.0f, 1.0f);
      if (bk > 0.002f) gfx_rrect(bx, by, bw * bk, bh, 4.0f, RGBA(255, 255, 255, 88));
      if (pk > 0.002f) gfx_rrect(bx, by, bw * pk, bh, 4.0f, OTV_CYAN);
      if (osdRow == 0) {
        float hx = bx + bw * pk, hy = by + bh * 0.5f;
        gfx_circle(hx, hy, 15.0f, RGBA(0, 229, 255, 85));
        gfx_circle(hx, hy, 11.0f, OTV_CYAN);
        gfx_circle(hx, hy, 7.5f, RGB(255, 255, 255));
      }
    }

    if (seekBadgeTxt[0] && app_now() < seekBadgeUntil) {
      float sbx = bx + (dur > 0.5 ? bw * clampf((float)(pos / dur), 0.04f, 0.96f) : bw * 0.5f);
      float sbw = text_width(seekBadgeTxt, 18, 800, 0) + 26.0f;
      draw_focus_pill(sbx - sbw * 0.5f, by - 42.0f, sbw, 32.0f, 16.0f);
      text_draw(seekBadgeTxt, sbx, by - 35.0f, 18, 800, OTV_INK, 0, 0, ALIGN_CENTER);
    }

    char tPos[32], tDur[48];
    fmt_time(pos, tPos, sizeof tPos);
    if (dur > 0.5 && pos >= 0.0 && pos <= dur) {
      char tRem[32], tTot[32];
      fmt_time(dur - pos, tRem, sizeof tRem);
      fmt_time(dur, tTot, sizeof tTot);
      snprintf(tDur, sizeof tDur, "-%s  ·  %s", tRem, tTot);
    } else {
      fmt_time(dur, tDur, sizeof tDur);
    }
    text_draw(tPos, bx, by + 16.0f, 18, 600, RGBA(241, 245, 249, 235), 0, 0, ALIGN_LEFT);
    text_draw(tDur, bx + bw, by + 16.0f, 18, 600, RGBA(203, 213, 225, 210), 0, 0, ALIGN_RIGHT);

    /* Floating translucent pill buttons (10 compact actions, no enclosing box) */
    char spdLbl[16], slpLbl[20];
    snprintf(spdLbl, sizeof spdLbl, "%.2gx", SPEEDS[speedIdx]);
    if (sleepTimer.active) {
      int remM = (pux_sleep_remaining_sec(&sleepTimer, SDL_GetTicks()) + 59) / 60;
      snprintf(slpLbl, sizeof slpLbl, "Sleep %dm", remM);
    } else {
      snprintf(slpLbl, sizeof slpLbl, "Sleep");
    }
    const char *lbls[10];
    for (int i = 0; i < 10; i++) lbls[i] = DOCK_LABELS[i];
    lbls[1] = (st == VID_PAUSED) ? "Play" : "Pause";
    lbls[3] = spdLbl;
    lbls[7] = slpLbl;

    float btnY = SB_H - 84.0f;
    float btnH = 48.0f;
    float curX = bx;
    for (int i = 0; i < 10; i++) {
      float tw = text_width(lbls[i], 19, 600, 0);
      float btnW = tw + 36.0f;
      if (i == 9) curX = bx + bw - btnW; /* Pin VLC cleanly on right */
      int foc = (osdRow == 1 && dockIdx == i);
      if (foc) {
        draw_focus_pill(curX, btnY, btnW, btnH, 24.0f);
        text_draw(lbls[i], curX + btnW * 0.5f, btnY + 12.0f, 19, 700, OTV_INK, 0, 0, ALIGN_CENTER);
      } else {
        lglass_shell(curX, btnY, btnW, btnH, 24.0f, RGBA(12, 16, 26, 120), 0.85f);
        text_draw(lbls[i], curX + btnW * 0.5f, btnY + 12.0f, 19, 600, RGB(241, 245, 249), 0, 0, ALIGN_CENTER);
      }
      curX += btnW + 12.0f;
    }
  }

  gfx_opacity_pop();
}
