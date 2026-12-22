#include "core/app.h"
#include "core/cw.h"
#include "core/ep_watched.h"
#include "core/keys.h"
#include "core/tmdb.h"
#include "core/xtream.h"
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

static OtvItem curItem;
static TmdbMovieDetails tmdbDet;
static int hasTmdb = 0;
static int loadingTmdb = 0;

static OtvSeriesInfo serInfo;
static int hasSerInfo = 0;
static unsigned detailGen = 0;
static int loadingSeries = 0;
static int seasonIdx = 0;
static int epIdx = 0;
static float epScrollY = 0.0f;
static float epTargetScrollY = 0.0f;

static int focusRow = 0; /* Movie: 0 = Buttons, 1 = Cast | Series: 0 = Seasons, 1 = Episodes */
static int epCol = 0; /* Series ep row: 0 = Play Episode, 1 = Toggle Watched */
static int btnIdx = 0;
static int castIdx = 0;

static void on_tmdb_loaded(const TmdbMovieDetails *det, void *ud) {
  if ((unsigned)(uintptr_t)ud != detailGen) return;
  loadingTmdb = 0;
  if (det && det->id > 0) {
    tmdbDet = *det;
    hasTmdb = 1;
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
    seasonIdx = 0;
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
    {
      float y = epIdx * 94.0f, viewH = 450.0f;
      if (y - epTargetScrollY > viewH - 94.0f) epTargetScrollY = y - (viewH - 94.0f);
      if (epTargetScrollY < 0.0f) epTargetScrollY = 0.0f;
      epScrollY = epTargetScrollY;
    }
  } else if (info) {
    otv_series_info_free(info);
  }
}

static void detail_enter(const void *params) {
  detailGen++;
  if (params) curItem = *(const OtvItem *)params;
  memset(&tmdbDet, 0, sizeof tmdbDet);
  hasTmdb = 0;
  loadingTmdb = 0;
  if (hasSerInfo) {
    otv_series_info_free(&serInfo);
    hasSerInfo = 0;
  }
  loadingSeries = 0;
  focusRow = 0;
  btnIdx = 0;
  castIdx = 0;
  seasonIdx = 0;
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
  float y = epIdx * 94.0f;
  float viewH = 450.0f;
  if (y - epTargetScrollY > viewH - 94.0f) epTargetScrollY = y - (viewH - 94.0f);
  if (y - epTargetScrollY < 0.0f) epTargetScrollY = y;
  if (epTargetScrollY < 0.0f) epTargetScrollY = 0.0f;
}

static int detail_key(int k) {
  if (k == K_BACK) {
    app_back();
    return 1;
  }

  if (curItem.isSeries) {
    int ns = hasSerInfo ? serInfo.nseasons : 0;
    int ne = (hasSerInfo && seasonIdx < ns) ? serInfo.seasons[seasonIdx].count : 0;

    if (focusRow == 0) {
      if (k == K_UP) { topnav_focus((int)activeModeTab); return 1; }
      if (k == K_LEFT && seasonIdx > 0) { seasonIdx--; epIdx = 0; epCol = 0; epTargetScrollY = 0; sound_focus(); return 1; }
      if (k == K_RIGHT && seasonIdx + 1 < ns) { seasonIdx++; epIdx = 0; epCol = 0; epTargetScrollY = 0; sound_focus(); return 1; }
      if (k == K_DOWN && ne > 0) { focusRow = 1; epIdx = 0; epCol = 0; epTargetScrollY = 0; sound_focus(); return 1; }
      if (k == K_OK && ne > 0) { focusRow = 1; sound_focus(); return 1; }
      return 1;
    } else {
      if (k == K_UP) {
        if (epIdx > 0) { epIdx--; ensure_ep_visible(); sound_focus(); }
        else { focusRow = 0; sound_focus(); }
        return 1;
      }
      if (k == K_RIGHT && epCol == 0) { epCol = 1; sound_focus(); return 1; }
      if (k == K_LEFT && epCol == 1) { epCol = 0; sound_focus(); return 1; }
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
        player_set_series_id(curItem.seriesId);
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
    if (k == K_LEFT && btnIdx > 0) { btnIdx--; sound_focus(); return 1; }
    if (k == K_RIGHT && btnIdx + 1 < nBtns) { btnIdx++; sound_focus(); return 1; }
    if (k == K_DOWN && hasTmdb && tmdbDet.ncast > 0) { focusRow = 1; castIdx = 0; sound_focus(); return 1; }
    if (k == K_OK) {
      if (nBtns == 3) {
        if (btnIdx == 0) {
          player_play_item_at(&curItem, NULL, 0, 0, cw->posSec);
        } else if (btnIdx == 1) {
          player_play_item_at(&curItem, NULL, 0, 0, 0.0);
        } else {
          plat_play_external(curItem.streamUrl, curItem.title);
        }
      } else {
        if (btnIdx == 0) {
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
    if (k == K_LEFT && castIdx > 0) { castIdx--; sound_focus(); return 1; }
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
  /* Backdrop */
  const char *bdUrl = (hasTmdb && tmdbDet.backdropUrl[0]) ? tmdbDet.backdropUrl
                    : (hasSerInfo && serInfo.backdrop[0]) ? serInfo.backdrop
                    : NULL;
  if (bdUrl) {
    float asp = 0.0f;
    GLuint btex = img_get(bdUrl, 1280, 720, &asp);
    if (btex) {
      gfx_opacity_push(0.35f);
      gfx_image(btex, 0, 0, SB_W, SB_H, 0, 0xffffffffu, 0, 0, 1, 1);
      gfx_opacity_pop();
    }
  }
  gfx_rrect_v(0, 0, SB_W, SB_H, 0.0f, RGBA(10, 13, 22, 160), RGB(12, 11, 17));

  /* Left Poster (contain-fit, never cropped) */
  float px = 84.0f, py = 148.0f, pw = 340.0f, ph = 500.0f;
  gfx_rrect(px, py, pw, ph, 20.0f, RGB(20, 25, 38));
  const char *pUrl = (hasTmdb && tmdbDet.posterUrl[0]) ? tmdbDet.posterUrl : curItem.logo;
  if (pUrl && *pUrl) {
    float asp = 0.0f;
    GLuint ptex = img_get(pUrl, 340, 500, &asp);
    if (ptex) {
      float dw = pw - 16.0f, dh = ph - 16.0f;
      if (asp > 0.01f) {
        if (dw / dh > asp) { dw = dh * asp; }
        else { dh = dw / asp; }
      }
      gfx_image(ptex, px + (pw - dw) * 0.5f, py + (ph - dh) * 0.5f, dw, dh, 14.0f, 0xffffffffu, 0, 0, 1, 1);
    }
  }
  gfx_ring(px, py, pw, ph, 20.0f, 1.5f, RGBA(255, 255, 255, 45));

  /* Right Info Column */
  float ix = 470.0f;
  float iw = SB_W - ix - 84.0f;
  const char *title = (hasTmdb && tmdbDet.title[0]) ? tmdbDet.title : curItem.title;
  text_draw(title, ix, 150.0f, 46, 800, RGB(255, 255, 255), 0, iw, ALIGN_LEFT);

  /* Separate, clearly labeled IMDb / TMDB score pills + clean metadata line */
  float mx = ix;
  if (hasTmdb && tmdbDet.imdbRating[0]) {
    char pill[32];
    snprintf(pill, sizeof pill, "IMDb %s", tmdbDet.imdbRating);
    float pw = text_width(pill, 19, 800, 0) + 26.0f;
    gfx_rrect(mx, 208.0f, pw, 36.0f, 10.0f, RGBA(245, 197, 24, 48));
    gfx_ring(mx, 208.0f, pw, 36.0f, 10.0f, 1.5f, RGB(245, 197, 24));
    text_draw(pill, mx + pw * 0.5f, 215.0f, 19, 800, RGB(245, 197, 24), 0, 0, ALIGN_CENTER);
    mx += pw + 12.0f;
  }
  if (hasTmdb && tmdbDet.tmdbRating[0]) {
    char pill[32];
    snprintf(pill, sizeof pill, "TMDB %s", tmdbDet.tmdbRating);
    float pw = text_width(pill, 19, 800, 0) + 26.0f;
    gfx_rrect(mx, 208.0f, pw, 36.0f, 10.0f, RGBA(56, 189, 248, 42));
    gfx_ring(mx, 208.0f, pw, 36.0f, 10.0f, 1.5f, ACC);
    text_draw(pill, mx + pw * 0.5f, 215.0f, 19, 800, ACC, 0, 0, ALIGN_CENTER);
    mx += pw + 12.0f;
  }

  char meta[256] = "";
  if (hasTmdb) {
    if (tmdbDet.year > 0) snprintf(meta, sizeof meta, "%d", tmdbDet.year);
    if (tmdbDet.runtime[0]) {
      if (meta[0]) strncat(meta, "   |   ", sizeof meta - strlen(meta) - 1);
      strncat(meta, tmdbDet.runtime, sizeof meta - strlen(meta) - 1);
    }
    if (tmdbDet.genres[0]) {
      if (meta[0]) strncat(meta, "   |   ", sizeof meta - strlen(meta) - 1);
      strncat(meta, tmdbDet.genres, sizeof meta - strlen(meta) - 1);
    }
  } else {
    snprintf(meta, sizeof meta, "%s%s%s", curItem.category,
             curItem.releaseDate[0] ? "   |   " : "", curItem.releaseDate);
  }
  if (meta[0]) {
    text_draw(meta, mx, 215.0f, 21, 600, RGBA(203, 213, 225, 235), 0, iw - (mx - ix), ALIGN_LEFT);
  }

  const char *plot = (hasTmdb && tmdbDet.overview[0]) ? tmdbDet.overview
                   : (hasSerInfo && serInfo.plot[0]) ? serInfo.plot
                   : curItem.plot;
  if (plot && *plot) {
    text_draw_wrapped(plot, ix, 260.0f, iw, 4, 21, 400, RGBA(226, 232, 240, 230), 0, ALIGN_LEFT, 31.0f);
  } else if (loadingTmdb || loadingSeries) {
    text_draw("Loading details...", ix, 260.0f, 21, 500, RGBA(148, 163, 184, 200), 0, iw, ALIGN_LEFT);
  }

  if (curItem.isSeries) {
    /* Seasons Pills */
    if (hasSerInfo && serInfo.nseasons > 0) {
      float sx = ix, sy = 420.0f;
      for (int i = 0; i < serInfo.nseasons; i++) {
        char sl[32];
        snprintf(sl, sizeof sl, "Season %d", serInfo.seasons[i].seasonNum);
        float tw = text_width(sl, 20, 600, 0);
        float sw = tw + 36.0f;
        if (sx + sw > SB_W - 84.0f) break;
        int foc = (focusRow == 0 && !topNav.active && seasonIdx == i);
        int act = (seasonIdx == i);
        if (foc) {
          gfx_rrect(sx, sy, sw, 46.0f, 23.0f, ACC);
          text_draw(sl, sx + sw * 0.5f, sy + 12.0f, 20, 700, RGB(10, 14, 24), 0, 0, ALIGN_CENTER);
        } else if (act) {
          gfx_rrect(sx, sy, sw, 46.0f, 23.0f, RGBA(56, 189, 248, 55));
          gfx_ring(sx, sy, sw, 46.0f, 23.0f, 1.5f, ACC);
          text_draw(sl, sx + sw * 0.5f, sy + 12.0f, 20, 700, RGB(255, 255, 255), 0, 0, ALIGN_CENTER);
        } else {
          gfx_rrect(sx, sy, sw, 46.0f, 23.0f, RGBA(255, 255, 255, 22));
          text_draw(sl, sx + sw * 0.5f, sy + 12.0f, 20, 500, RGBA(203, 213, 225, 220), 0, 0, ALIGN_CENTER);
        }
        sx += sw + 12.0f;
      }

      /* Season watched summary + mini progress bar */
      const OtvSeason *sn = &serInfo.seasons[seasonIdx];
      int watchedCnt = 0;
      int nextUpIdx = -1;
      for (int i = 0; i < sn->count; i++) {
        if (ep_is_watched(sn->eps[i].streamUrl)) watchedCnt++;
        else if (nextUpIdx < 0) nextUpIdx = i;
      }
      {
        char sum[96];
        snprintf(sum, sizeof sum, "Season %d  ·  %d / %d watched", sn->seasonNum, watchedCnt, sn->count);
        text_draw(sum, ix, 480.0f, 18, 700, RGBA(203, 213, 225, 230), 0, 0, ALIGN_LEFT);
        float pbx = ix + 300.0f, pby = 487.0f, pbw = 180.0f;
        gfx_rrect(pbx, pby, pbw, 6.0f, 3.0f, RGBA(255, 255, 255, 32));
        if (sn->count > 0 && watchedCnt > 0) {
          float frac = (float)watchedCnt / (float)sn->count;
          gfx_rrect(pbx, pby, pbw * frac, 6.0f, 3.0f, RGB(52, 211, 153));
        }
        text_draw("OK: Play   ·   Right: Toggle Watched", ix + iw, 480.0f, 16, 500, RGBA(148, 163, 184, 210), 0, 0, ALIGN_RIGHT);
      }

      /* Episodes List */
      float ey0 = 518.0f;
      for (int i = 0; i < sn->count; i++) {
        float ey = ey0 + i * 94.0f - epScrollY;
        if (ey < ey0 - 46.0f || ey > SB_H - 36.0f) continue;
        const OtvEpisode *ep = &sn->eps[i];
        int focRow = (focusRow == 1 && !topNav.active && epIdx == i);
        int foc = (focRow && epCol == 0);
        int focWatch = (focRow && epCol == 1);
        int watched = ep_is_watched(ep->streamUrl);
        const OtvCwItem *epCw = (!watched) ? cw_find(ep->streamUrl) : NULL;
        int isResume = (epCw && epCw->posSec > 10.0);
        int isNextUp = (!watched && !isResume && i == nextUpIdx);

        uint32_t rowBg = foc ? ACC : (watched ? RGBA(20, 40, 36, 190) : RGBA(255, 255, 255, 18));
        uint32_t rowBd = foc ? RGB(255, 255, 255) : (watched ? RGBA(52, 211, 153, 85) : (isResume ? RGBA(56, 189, 248, 95) : RGBA(255, 255, 255, 24)));
        gfx_rrect(ix, ey, iw, 80.0f, 16.0f, rowBg);
        gfx_ring(ix, ey, iw, 80.0f, 16.0f, foc ? 2.0f : 1.0f, rowBd);

        /* Episode number pill */
        char epCode[16];
        snprintf(epCode, sizeof epCode, "E%02d", ep->epNum);
        uint32_t numBg = foc ? RGB(10, 14, 24) : (watched ? RGBA(52, 211, 153, 55) : RGBA(255, 255, 255, 24));
        uint32_t numFg = foc ? ACC : (watched ? RGB(52, 211, 153) : RGB(226, 232, 240));
        gfx_rrect(ix + 16.0f, ey + 18.0f, 68.0f, 44.0f, 12.0f, numBg);
        text_draw(epCode, ix + 50.0f, ey + 28.0f, 20, 800, numFg, 0, 0, ALIGN_CENTER);

        /* Title & optional duration subtitle */
        int hasDur = (ep->duration[0] && strcmp(ep->duration, "0") != 0 && strcmp(ep->duration, "00:00:00") != 0);
        float titleY = hasDur ? (ey + 16.0f) : (ey + 27.0f);
        uint32_t titleFg = foc ? RGB(10, 14, 24) : (watched ? RGBA(203, 213, 225, 215) : RGB(248, 250, 252));
        text_draw(ep->title, ix + 102.0f, titleY, 22, 700, titleFg, 0, iw - 290.0f, ALIGN_LEFT);
        if (hasDur) {
          text_draw(ep->duration, ix + 102.0f, ey + 46.0f, 16, 500,
                    foc ? RGBA(15, 23, 42, 210) : RGBA(148, 163, 184, 220), 0, iw - 290.0f, ALIGN_LEFT);
        }

        /* Status pill on right: WATCHED / RESUME / NEXT UP */
        const char *stTxt = NULL;
        char resTxt[32];
        uint32_t stBg = 0, stFg = 0;
        if (watched) {
          stTxt = "\xe2\x9c\x93 WATCHED";
          stBg = foc ? RGB(10, 14, 24) : RGBA(16, 185, 129, 52);
          stFg = RGB(52, 211, 153);
        } else if (isResume) {
          int rm = (int)(epCw->posSec / 60.0);
          snprintf(resTxt, sizeof resTxt, "RESUME · %dm", rm > 0 ? rm : 1);
          stTxt = resTxt;
          stBg = foc ? RGB(10, 14, 24) : RGBA(56, 189, 248, 48);
          stFg = ACC;
        } else if (isNextUp) {
          stTxt = "NEXT UP";
          stBg = foc ? RGB(10, 14, 24) : RGBA(245, 197, 24, 42);
          stFg = RGB(245, 197, 24);
        }
        if (focWatch && !watched) {
          stTxt = "MARK WATCHED";
          stBg = ACC;
          stFg = RGB(10, 14, 24);
        } else if (focWatch && watched) {
          stTxt = "✓ WATCHED";
          stBg = RGB(52, 211, 153);
          stFg = RGB(10, 14, 24);
        }
        if (stTxt) {
          float sw = text_width(stTxt, 15, 800, 0) + 24.0f;
          float sx = ix + iw - sw - 18.0f;
          float sy = ey + 24.0f;
          gfx_rrect(sx, sy, sw, 32.0f, 10.0f, stBg);
          gfx_ring(sx, sy, sw, 32.0f, 10.0f, focWatch ? 2.5f : 1.2f, focWatch ? RGB(255, 255, 255) : stFg);
          text_draw(stTxt, sx + sw * 0.5f, sy + 7.0f, 15, 800, stFg, 0, 0, ALIGN_CENTER);
        }

        /* Thin bottom progress bar for in-progress episodes */
        if (isResume && epCw->durSec > 10.0) {
          float pct = clampf((float)(epCw->posSec / epCw->durSec), 0.04f, 1.0f);
          gfx_rrect(ix + 102.0f, ey + 70.0f, iw - 126.0f, 4.0f, 2.0f,
                    foc ? RGBA(10, 14, 24, 80) : RGBA(255, 255, 255, 32));
          gfx_rrect(ix + 102.0f, ey + 70.0f, (iw - 126.0f) * pct, 4.0f, 2.0f,
                    foc ? RGB(10, 14, 24) : ACC);
        }
      }
    }
    return;
  }

  /* Movie Action Buttons */
  const OtvCwItem *cw = cw_find(curItem.streamUrl);
  int nBtns = (cw && cw->posSec > 10.0) ? 3 : 2;
  const char *btns3[3] = { "Resume", "Start from Beginning", "Open in VLC" };
  const char *btns2[2] = { "Play Movie", "Open in VLC" };
  const char **btns = (nBtns == 3) ? btns3 : btns2;
  float bx = ix, by = 430.0f;
  for (int i = 0; i < nBtns; i++) {
    float bw = 240.0f, bh = 58.0f;
    int foc = (focusRow == 0 && !topNav.active && btnIdx == i);
    if (foc) {
      gfx_rrect(bx, by, bw, bh, 16.0f, ACC);
      text_draw(btns[i], bx + bw * 0.5f, by + 16.0f, 22, 700, RGB(10, 14, 24), 0, 0, ALIGN_CENTER);
    } else {
      gfx_rrect(bx, by, bw, bh, 16.0f, RGBA(255, 255, 255, 24));
      gfx_ring(bx, by, bw, bh, 16.0f, 1.5f, RGBA(255, 255, 255, 45));
      text_draw(btns[i], bx + bw * 0.5f, by + 16.0f, 22, 600, RGB(255, 255, 255), 0, 0, ALIGN_CENTER);
    }
    bx += bw + 20.0f;
  }

  /* Top Cast Row */
  if (hasTmdb && tmdbDet.ncast > 0) {
    text_draw("Top Cast (Click actor to search films)", ix, 534.0f, 22, 700, RGB(226, 232, 240), 0, 0, ALIGN_LEFT);
    int show = tmdbDet.ncast < 8 ? tmdbDet.ncast : 8;
    float cx0 = ix, cy = 580.0f, cw = 166.0f, ch = 228.0f, gap = 16.0f;
    for (int i = 0; i < show; i++) {
      float cx = cx0 + i * (cw + gap);
      if (cx + cw > SB_W - 40.0f) break;
      int foc = (focusRow == 1 && !topNav.active && castIdx == i);
      if (foc) gfx_scale_push(1.06f, 1.06f, cx + cw * 0.5f, cy + ch * 0.5f);
      gfx_rrect(cx, cy, cw, ch, 16.0f, RGB(22, 29, 46));
      if (tmdbDet.cast[i].profileUrl[0]) {
        float asp = 0.0f;
        GLuint ctex = img_get(tmdbDet.cast[i].profileUrl, 150, 150, &asp);
        if (ctex) gfx_image(ctex, cx + 18.0f, cy + 14.0f, cw - 36.0f, 126.0f, 12.0f, 0xffffffffu, 0, 0, 1, 1);
      }
      text_draw(tmdbDet.cast[i].name, cx + cw * 0.5f, cy + 150.0f, 17, 700, RGB(255, 255, 255), 0, cw - 16.0f, ALIGN_CENTER);
      text_draw(tmdbDet.cast[i].character, cx + cw * 0.5f, cy + 180.0f, 14, 500, RGBA(148, 163, 184, 225), 0, cw - 16.0f, ALIGN_CENTER);
      if (foc) {
        gfx_ring_out(cx, cy, cw, ch, 16.0f, 3.5f, ACC);
        gfx_scale_pop();
      } else {
        gfx_ring(cx, cy, cw, ch, 16.0f, 1.0f, RGBA(148, 163, 184, 48));
      }
    }
  }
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
