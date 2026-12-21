#include "screens/player.h"
#include "core/app.h"
#include "core/cw.h"
#include "core/checkpoint.h"
#include "core/lineup.h"
#include "core/stream_recovery.h"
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
static char curUrl[1024];

static LiveLineup liveLineup;
static int streamIdx = 0;
static int subPos = -1;

/* OSD & HUD state */
static Tween osdAlpha;
static double osdHideAt = 0;
static int osdVisible = 0;
static int osdRow = 0; /* 0 = seekbar/live, 1 = VOD action dock */
static int dockIdx = 1; /* 1 = Play/Pause default */

/* Direct channel number entry */
static char numBuf[8];
static int numLen = 0;
static double numExpireAt = 0;

/* Speed presets */
static const float SPEEDS[] = { 0.5f, 0.75f, 1.0f, 1.25f, 1.5f, 2.0f };
static int speedIdx = 2;
static int aspectMode = 0;
static const char *ASPECT_NAMES[3] = { "Auto", "16:9 Fill", "Zoom" };

static const char *DOCK_LABELS[8] = {
  "-10s", "Pause", "+10s", "1.0x", "Audio", "Subtitles", "Restart", "Open in VLC"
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

static void start_stream(const char *url, int isLive) {
  checkpoint = (PlaybackCheckpoint){.lastMs = SDL_GetTicks()};
  snprintf(curUrl, sizeof curUrl, "%s", url ? url : "");
  video_set_window(0, 0, SB_W, SB_H);
  video_set_live(isLive);
  video_load(curUrl);
}

static void play_item_internal(const OtvItem *item, const OtvItem *source, const int *indices, int count, int idx) {
  if (!item) return;
  memset(&curItem, 0, sizeof curItem);
  curItem = *item;
  pIsLive = (!item->isVod && !item->isSeries);
  snprintf(curTitle, sizeof curTitle, "%s", item->title[0] ? item->title : "OpenTV");
  snprintf(curSub, sizeof curSub, "%s", item->category);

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
  start_stream(u, pIsLive);
  show_osd(4.0f);
  sound_quiet(1);
}

void player_play_item(const OtvItem *item, const OtvItem *lineup, int lineupCount, int idx) {
  play_item_internal(item, lineup, NULL, lineupCount, idx);
}

void player_play_indexed(const OtvItem *item, const OtvItem *source, const int *indices, int count, int pos) {
  play_item_internal(item, source, indices, count, pos);
}

static double pendingSeekSec = 0.0;

void player_play_item_at(const OtvItem *item, const OtvItem *lineup, int lineupCount, int lineupIdx, double startSec) {
  pendingSeekSec = (!item) ? 0.0 : startSec;
  player_play_item(item, lineup, lineupCount, lineupIdx);
}

void player_play_episode(const char *seriesTitle, const OtvEpisode *ep, const char *posterUrl) {
  (void)posterUrl;
  if (!ep || !ep->streamUrl[0]) {
    toast("Missing episode URL", 2500, "ERROR");
    return;
  }
  memset(&curItem, 0, sizeof curItem);
  curItem.isSeries = 1;
  snprintf(curItem.title, sizeof curItem.title, "%s - S%02dE%02d",
           seriesTitle ? seriesTitle : "Series", ep->season, ep->epNum);
  if (posterUrl) snprintf(curItem.logo, sizeof curItem.logo, "%s", posterUrl);
  snprintf(curItem.streamUrl, sizeof curItem.streamUrl, "%s", ep->streamUrl);
  pendingSeekSec = 0.0;
  pIsLive = 0;
  lineup_clear(&liveLineup);
  streamIdx = 0;
  subPos = -1;

  snprintf(curTitle, sizeof curTitle, "%s", seriesTitle ? seriesTitle : "Series");
  snprintf(curSub, sizeof curSub, "S%02d E%02d - %s", ep->season, ep->epNum, ep->title);

  pOpen = 1;
  osdRow = 0;
  dockIdx = 1;
  speedIdx = 2;
  numLen = 0;
  numBuf[0] = 0;
  video_set_rate(1.0f);
  recovery_reset(&recovery, 0, 1, 0, SDL_GetTicks());
  start_stream(ep->streamUrl, 0);
  show_osd(4.0f);
  sound_quiet(1);
}

static void save_progress(int force) {
  if (!pOpen || pIsLive || pendingSeekSec > 0.0) return;
  double pos = video_time(), dur = video_duration();
  if (!checkpoint_due(&checkpoint, SDL_GetTicks(), video_state(), pos, dur,
                      pIsLive, video_settling(), force)) return;
  cw_save(&curItem, curUrl, pos, dur);
  store_checkpoint();
}

void player_checkpoint(void) { save_progress(1); }

void player_close(void) {
  if (!pOpen) return;
  player_checkpoint();
  pendingSeekSec = 0.0;
  pOpen = 0;
  osdVisible = 0;
  numLen = 0;
  numBuf[0] = 0;
  tween_set(&osdAlpha, 0.0f);
  video_unload();
  lineup_clear(&liveLineup);
  recovery_reset(&recovery, 0, 1, 0, 0);
  sound_quiet(0);
}

int player_is_open(void) { return pOpen; }
int player_is_idle(void) { return pOpen && !osdVisible && osdAlpha.v < 0.01f && video_state() == VID_PLAYING; }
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

static void cycle_audio(void) {
  VidTrack tr[16];
  int n = video_audio_tracks(tr, 16);
  if (n <= 1) {
    toast(n == 1 ? "Only 1 audio track" : "No audio tracks", 2000, "AUDIO");
    return;
  }
  int cur = video_audio_current();
  int nextPos = 0;
  for (int i = 0; i < n; i++) {
    if (tr[i].idx == cur) { nextPos = (i + 1) % n; break; }
  }
  video_select_audio(tr[nextPos].idx);
  char msg[128];
  snprintf(msg, sizeof msg, "Audio: %s (%s)", tr[nextPos].name[0] ? tr[nextPos].name : "Track",
           tr[nextPos].lang[0] ? tr[nextPos].lang : "und");
  toast(msg, 2400, "AUDIO");
}

static void cycle_subs(void) {
  VidTrack tr[16];
  int n = video_text_tracks(tr, 16);
  if (n <= 0) {
    toast("No embedded subtitles", 2000, "SUBS");
    return;
  }
  subPos++;
  if (subPos >= n) {
    subPos = -1;
    video_select_text(-1);
    toast("Subtitles: Off", 2000, "SUBS");
  } else {
    video_select_text(tr[subPos].idx);
    char msg[128];
    snprintf(msg, sizeof msg, "Subs: %s (%s)", tr[subPos].name[0] ? tr[subPos].name : "Track",
             tr[subPos].lang[0] ? tr[subPos].lang : "und");
    toast(msg, 2200, "SUBS");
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
      cycle_audio();
      show_osd(4.0f);
      break;
    case 5:
      cycle_subs();
      show_osd(4.0f);
      break;
    case 6:
      pendingSeekSec = 0.0;
      recovery_reset(&recovery, 0, curItem.nstreams, streamIdx, SDL_GetTicks());
      video_seek(0.0);
      video_play();
      show_osd(4.0f);
      toast("Restarted", 1800, "VOD");
      break;
    case 7:
      plat_play_external(curUrl, curTitle);
      player_close();
      break;
    default:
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

  if (k == K_BACK) {
    if (!pIsLive && osdVisible && osdRow == 1) {
      osdRow = 0;
      hide_osd();
      return 1;
    }
    player_close();
    sound_play(SND_TAB);
    return 1;
  }

  if (pIsLive) {
    if (k == K_UP || k == K_CH_UP) { zap_channel(-1); return 1; }
    if (k == K_DOWN || k == K_CH_DOWN) { zap_channel(1); return 1; }
    if (k == K_INFO || k == K_RED || k == K_GREEN) { cycle_aspect(); return 1; }
    if (k == K_LEFT || k == K_RIGHT) {
      if (curItem.nstreams > 1) {
        int dir = (k == K_RIGHT) ? 1 : -1;
        streamIdx = (streamIdx + dir + curItem.nstreams) % curItem.nstreams;
        recovery_reset(&recovery, 1, curItem.nstreams, streamIdx, SDL_GetTicks());
        start_stream(curItem.streams[streamIdx].url, 1);
        char msg[64];
        snprintf(msg, sizeof msg, "Stream %d of %d", streamIdx + 1, curItem.nstreams);
        toast(msg, 2200, "LIVE");
        show_osd(4.0f);
      } else {
        cycle_aspect();
      }
      return 1;
    }
    if (k == K_OK) {
      if (numLen > 0) {
        int n = atoi(numBuf);
        numLen = 0;
        numBuf[0] = 0;
        tune_channel_number(n);
      } else if (osdVisible) {
        hide_osd();
      } else {
        show_osd(4.0f);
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
      if (dockIdx < 7) dockIdx++;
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
    if (k == K_OK) {
      run_dock_action(dockIdx);
      return 1;
    }
    return 1;
  }

  /* osdRow == 0 (Seek bar & quick playback) */
  if (k == K_DOWN) {
    osdRow = 1;
    show_osd(5.0f);
    sound_focus();
    return 1;
  }
  if (k == K_LEFT) {
    double t = video_time();
    video_seek(t > 10.0 ? t - 10.0 : 0.0);
    show_osd(4.0f);
    return 1;
  }
  if (k == K_RIGHT) {
    video_seek(video_time() + 10.0);
    show_osd(4.0f);
    return 1;
  }
  if (k == K_OK) {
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

  if (pendingSeekSec > 0.0 && video_state() == VID_PLAYING) {
    video_seek(pendingSeekSec);
    pendingSeekSec = 0.0;
  }

  save_progress(0);

  /* Bounded stream recovery: stall/buffering detection, reconnects, backups & stream memory */
  {
    uint32_t nowMs = SDL_GetTicks();
    VidState rst = video_state();
    int nextIdx = streamIdx;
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

  /* Auto-hide OSD when playing */
  VidState st = video_state();
  if (osdVisible && st == VID_PLAYING && app_now() >= osdHideAt) {
    osdRow = 0;
    hide_osd();
  }
}

void player_draw(void) {
  if (!pOpen) return;

  VidState st = video_state();

  /* Top-right channel number entry badge */
  if (pIsLive && numLen > 0) {
    glass_draw(SB_W - 240.0f, 54.0f, 160.0f, 76.0f, 18.0f, 0.92f, 1, 0, NULL);
    text_draw(numBuf, SB_W - 160.0f, 70.0f, 38, 800, ACC, 2.0f, 0, ALIGN_CENTER);
  }

  /* Center loading / buffering / error indicator */
  if (st == VID_LOADING || st == VID_BUFFERING) {
    glass_draw(SB_W * 0.5f - 170.0f, SB_H * 0.5f - 42.0f, 340.0f, 84.0f, 22.0f, 0.86f, 0, 0, NULL);
    text_draw(st == VID_LOADING ? "Connecting..." : "Buffering...", SB_W * 0.5f, SB_H * 0.5f - 16.0f,
              26, 600, RGB(241, 245, 249), 0, 0, ALIGN_CENTER);
  } else if (st == VID_ERROR) {
    glass_draw(SB_W * 0.5f - 260.0f, SB_H * 0.5f - 54.0f, 520.0f, 108.0f, 22.0f, 0.92f, 1, 0, NULL);
    const char *err = video_error();
    text_draw(err && *err ? err : "Playback error", SB_W * 0.5f, SB_H * 0.5f - 28.0f,
              24, 700, RGB(248, 113, 113), 0, 480.0f, ALIGN_CENTER);
    text_draw(!pIsLive ? "Press OK to Open in VLC  |  Back to Exit" : "Press Back or switch stream",
              SB_W * 0.5f, SB_H * 0.5f + 10.0f,
              18, 500, RGBA(203, 213, 225, 220), 0, 0, ALIGN_CENTER);
  }

  float a = osdAlpha.v;
  if (a < 0.01f) return;

  gfx_opacity_push(a);

  /* Bottom gradient vignette */
  gfx_rrect_v(0, SB_H - 380.0f, SB_W, 380.0f, 0.0f, RGBA(8, 12, 20, 0), RGBA(8, 12, 20, 225));

  if (pIsLive) {
    /* Live TV Zap HUD */
    float hx = 100.0f, hy = 830.0f, hw = SB_W - 200.0f, hh = 180.0f;
    glass_draw(hx, hy, hw, hh, 24.0f, a, 1, 0, NULL);

    /* LIVE pill */
    gfx_rrect(hx + 34.0f, hy + 28.0f, 88.0f, 34.0f, 10.0f, RGB(220, 38, 38));
    text_draw("LIVE", hx + 78.0f, hy + 34.0f, 18, 800, RGB(255, 255, 255), 1.0f, 0, ALIGN_CENTER);

    char titleLine[300];
    if (liveLineup.count > 0) snprintf(titleLine, sizeof titleLine, "%d / %d  %s", liveLineup.pos + 1, liveLineup.count, curTitle);
    else snprintf(titleLine, sizeof titleLine, "%s", curTitle);
    text_draw(titleLine, hx + 142.0f, hy + 24.0f, 34, 700, RGB(255, 255, 255), 0, hw - 420.0f, ALIGN_LEFT);
    text_draw(curSub, hx + 142.0f, hy + 72.0f, 20, 500, RGBA(148, 163, 184, 230), 0, hw - 420.0f, ALIGN_LEFT);

    /* Resolution / Stream info on right */
    int vw = video_width(), vh = video_height();
    if (vw > 0 && vh > 0) {
      char res[48];
      snprintf(res, sizeof res, "%dx%d", vw, vh);
      text_draw(res, hx + hw - 36.0f, hy + 32.0f, 22, 700, ACC, 0, 0, ALIGN_RIGHT);
    }
    if (curItem.nstreams > 1) {
      char stStr[48];
      snprintf(stStr, sizeof stStr, "Stream %d / %d", streamIdx + 1, curItem.nstreams);
      text_draw(stStr, hx + hw - 36.0f, hy + 68.0f, 19, 600, RGBA(203, 213, 225, 220), 0, 0, ALIGN_RIGHT);
    }

    char hints[192];
    snprintf(hints, sizeof hints,
             "Up/Down: Channel   |   Left/Right: %s   |   Menu/Info: Aspect (%s)   |   Back: Exit",
             curItem.nstreams > 1 ? "Stream" : "Aspect", ASPECT_NAMES[aspectMode]);
    text_draw(hints, hx + 36.0f, hy + 128.0f, 18, 500, RGBA(148, 163, 184, 210), 0, 0, ALIGN_LEFT);
  } else {
    /* VOD / Series Player OSD */
    float hx = 80.0f, hy = 770.0f, hw = SB_W - 160.0f, hh = 248.0f;
    glass_draw(hx, hy, hw, hh, 24.0f, a, 1, 0, NULL);

    text_draw(curTitle, hx + 36.0f, hy + 24.0f, 32, 700, RGB(255, 255, 255), 0, hw - 320.0f, ALIGN_LEFT);
    if (curSub[0]) {
      text_draw(curSub, hx + 36.0f, hy + 64.0f, 19, 500, RGBA(148, 163, 184, 220), 0, hw - 320.0f, ALIGN_LEFT);
    }

    int vw = video_width(), vh = video_height();
    if (vw > 0 && vh > 0) {
      char res[48];
      snprintf(res, sizeof res, "%dx%d", vw, vh);
      text_draw(res, hx + hw - 36.0f, hy + 30.0f, 20, 700, ACC, 0, 0, ALIGN_RIGHT);
    }

    /* Progress Bar */
    double pos = video_time();
    double dur = video_duration();
    double buf = video_buffered_end();
    float bx = hx + 36.0f, by = hy + 108.0f, bw = hw - 72.0f, bh = 10.0f;
    gfx_rrect(bx, by, bw, bh, 5.0f, RGBA(255, 255, 255, 36));
    if (dur > 0.5) {
      float bk = clampf((float)(buf / dur), 0.0f, 1.0f);
      float pk = clampf((float)(pos / dur), 0.0f, 1.0f);
      if (bk > 0.002f) gfx_rrect(bx, by, bw * bk, bh, 5.0f, RGBA(255, 255, 255, 70));
      if (pk > 0.002f) gfx_rrect(bx, by, bw * pk, bh, 5.0f, ACC);
      if (osdRow == 0) {
        gfx_rrect(bx + bw * pk - 9.0f, by - 4.0f, 18.0f, 18.0f, 9.0f, RGB(255, 255, 255));
      }
    }

    char tPos[32], tDur[32];
    fmt_time(pos, tPos, sizeof tPos);
    fmt_time(dur, tDur, sizeof tDur);
    text_draw(tPos, bx, by + 18.0f, 18, 600, RGB(226, 232, 240), 0, 0, ALIGN_LEFT);
    text_draw(tDur, bx + bw, by + 18.0f, 18, 600, RGBA(148, 163, 184, 220), 0, 0, ALIGN_RIGHT);

    /* Action Dock (8 buttons) */
    char spdLbl[16];
    snprintf(spdLbl, sizeof spdLbl, "%.2gx", SPEEDS[speedIdx]);
    const char *lbls[8];
    for (int i = 0; i < 8; i++) lbls[i] = DOCK_LABELS[i];
    lbls[1] = (st == VID_PAUSED) ? "Play" : "Pause";
    lbls[3] = spdLbl;

    float btnY = hy + 162.0f;
    float btnH = 54.0f;
    float curX = hx + 36.0f;
    for (int i = 0; i < 8; i++) {
      float tw = text_width(lbls[i], 20, 600, 0);
      float btnW = tw + 46.0f;
      if (i == 7) curX = hx + hw - 36.0f - btnW; /* Pin Open in VLC cleanly on right */
      int foc = (osdRow == 1 && dockIdx == i);
      if (foc) {
        gfx_rrect(curX, btnY, btnW, btnH, 14.0f, ACC);
        text_draw(lbls[i], curX + btnW * 0.5f, btnY + 14.0f, 20, 700, RGB(10, 14, 24), 0, 0, ALIGN_CENTER);
      } else {
        gfx_rrect(curX, btnY, btnW, btnH, 14.0f, RGBA(255, 255, 255, 22));
        gfx_ring(curX, btnY, btnW, btnH, 14.0f, 1.0f, RGBA(255, 255, 255, 40));
        text_draw(lbls[i], curX + btnW * 0.5f, btnY + 14.0f, 20, 600, RGB(226, 232, 240), 0, 0, ALIGN_CENTER);
      }
      curX += btnW + 14.0f;
    }
  }

  gfx_opacity_pop();
}
