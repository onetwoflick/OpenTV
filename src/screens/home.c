#include "core/app.h"
#include "core/cw.h"
#include "core/keys.h"
#include "core/m3u.h"
#include "core/live_history.h"
#include "screens/browser.h"
#include "screens/player.h"
#include "ui/gfx.h"
#include "ui/img.h"
#include "ui/text.h"
#include "ui/sound.h"
#include <stdio.h>
#include <string.h>

typedef struct {
  const char *title;
  const char *sub;
  const char *section;
  uint32_t c1, c2;
} HomeCard;

static const HomeCard LIVE_CARDS[] = {
  { "MALAYALAM LIVE", "News, Entertainment & Movies", "malayalam", RGB(229, 57, 53), RGB(183, 28, 28) },
  { "LIVE NBA GAMES", "Live Games & In-Arena Feeds", "live-nba", RGB(201, 8, 42), RGB(23, 64, 139) },
  { "US SPORTS & ESPN+", "NFL, UFC, MMA & Sports", "live-sports", RGB(5, 150, 105), RGB(6, 95, 70) },
  { "US NEWS", "CNN, FOX, MSNBC & Live News", "live-news", RGB(37, 99, 235), RGB(29, 78, 216) },
  { "US ENTERTAINMENT", "USA Entertainment & Premium", "live-ent", RGB(234, 88, 12), RGB(154, 52, 18) },
  { "US LOCAL STATIONS", "ABC, CBS, NBC, FOX, PBS, CW", "live-local", RGB(13, 148, 136), RGB(17, 94, 89) },
  { "ENGLISH ALL (CURATED)", "News, Sports & Entertainment", "english", RGB(147, 51, 234), RGB(88, 28, 135) }
};

static const HomeCard MOVIE_CARDS[] = {
  { "MALAYALAM MOVIES", "Latest & Classic Malayalam Cinema", "vod-malayalam", RGB(229, 57, 53), RGB(183, 28, 28) },
  { "SOUTH INDIAN", "Tamil, Telugu, Kannada & Malayalam", "vod-south-indian", RGB(13, 148, 136), RGB(17, 94, 89) },
  { "NEW RELEASES", "Recently Added Latest Movies", "vod-latest", RGB(239, 68, 68), RGB(127, 29, 29) },
  { "4K UHD MOVIES", "Ultra HD & HDR Streams", "vod-4k", RGB(14, 165, 233), RGB(3, 105, 161) },
  { "NETFLIX 4K", "Netflix Originals & 4K Films", "vod-netflix-4k", RGB(220, 38, 38), RGB(127, 29, 29) },
  { "NETFLIX MOVIES", "Netflix English & Global", "vod-netflix", RGB(185, 28, 28), RGB(69, 10, 10) },
  { "DISNEY+", "Disney, Pixar & Marvel", "vod-disney", RGB(37, 99, 235), RGB(30, 58, 138) },
  { "HBO & PRIME", "HBO Max & Amazon Prime", "vod-hbo-prime", RGB(147, 51, 234), RGB(88, 28, 135) },
  { "VOD SPORTS", "Sports Replays & Documentaries", "vod-sports", RGB(5, 150, 105), RGB(6, 95, 70) },
  { "APPLE TV+", "Apple Originals", "vod-apple", RGB(71, 85, 105), RGB(15, 23, 42) },
  { "PARAMOUNT+", "Paramount Movies", "vod-paramount", RGB(245, 158, 11), RGB(180, 83, 9) }
};

static const HomeCard SERIES_CARDS[] = {
  { "INDIAN SERIES", "Malayalam, Hindi & Indian Shows", "indian", RGB(229, 57, 53), RGB(183, 28, 28) },
  { "NETFLIX SERIES", "Netflix Originals & Shows", "netflix", RGB(185, 28, 28), RGB(69, 10, 10) },
  { "NEW & LATEST", "Recently Added TV Shows", "latest", RGB(37, 99, 235), RGB(30, 58, 138) },
  { "DOCUMENTARIES", "Docuseries & Specials", "doc", RGB(5, 150, 105), RGB(6, 95, 70) },
  { "ALL SERIES", "Browse Complete Catalog", "all", RGB(13, 148, 136), RGB(17, 94, 89) }
};

static int focusIdx = 0;
static float scrollY = 0.0f;
static float targetScrollY = 0.0f;
static int inCw = 0;
static int cwIdx = 0;
static int cwBtn = 0; /* 0 = Resume, 1 = Start from Beginning */
static int inLh = 0;
static int lhIdx = 0;
static int lhBtn = 0; /* 0 = Tune, 1 = Unfavourite / Favourite */

static int current_card_count(void) {
  switch (activeModeTab) {
    case TAB_FREE:   return m3u_feed_count();
    case TAB_LIVE:   return (int)(sizeof LIVE_CARDS / sizeof LIVE_CARDS[0]);
    case TAB_MOVIES: return (int)(sizeof MOVIE_CARDS / sizeof MOVIE_CARDS[0]);
    case TAB_SERIES: return (int)(sizeof SERIES_CARDS / sizeof SERIES_CARDS[0]);
    default:         return m3u_feed_count();
  }
}

static int home_cw_visible(void) {
  return (activeModeTab == TAB_MOVIES || activeModeTab == TAB_SERIES) && cw_count() > 0;
}

static int home_lh_visible(void) {
  return activeModeTab == TAB_LIVE && lh_home_count() > 0;
}

static void ensure_visible(void) {
  int row = focusIdx / 4;
  float rowH = 292.0f;
  float baseOff = (home_cw_visible() || home_lh_visible()) ? 504.0f : 224.0f;
  float y = baseOff + row * rowH;
  if (y - targetScrollY > SB_H - 320.0f) targetScrollY = y - (SB_H - 320.0f);
  if (y - targetScrollY < 224.0f) targetScrollY = y - 224.0f;
  if (targetScrollY < 0.0f) targetScrollY = 0.0f;
}

static void home_enter(const void *p) {
  (void)p;
  int n = current_card_count();
  if (focusIdx >= n) focusIdx = 0;
  inCw = 0;
  cwBtn = 0;
  inLh = 0;
  lhBtn = 0;
  if (cwIdx >= cw_count()) cwIdx = 0;
  if (lhIdx >= lh_home_count()) lhIdx = 0;
  scrollY = 0.0f;
  targetScrollY = 0.0f;
}

static int home_key(int k) {
  int n = current_card_count();
  if (focusIdx >= n) focusIdx = 0;
  int cwN = home_cw_visible() ? cw_count() : 0;
  if (cwN == 0) { inCw = 0; cwBtn = 0; }
  int lhN = home_lh_visible() ? lh_home_count() : 0;
  if (lhN == 0) { inLh = 0; lhBtn = 0; }

  if (inLh && lhN > 0) {
    if (lhIdx >= lhN) lhIdx = lhN - 1;
    if (k == K_LONG_OK) {
      lhBtn = (lhBtn == 0) ? 1 : 0;
      sound_focus();
      return 1;
    }
    if (k == K_LEFT) {
      if (lhBtn == 2) { lhBtn = 1; sound_focus(); }
      else if (lhIdx > 0) { lhIdx--; lhBtn = 0; sound_focus(); }
      return 1;
    }
    if (k == K_RIGHT) {
      const LiveHistItem *lhCur = lh_home_get(lhIdx);
      if (lhBtn == 1 && lhCur && !lhCur->isFav) { lhBtn = 2; sound_focus(); }
      else if (lhIdx + 1 < lhN) { lhIdx++; lhBtn = 0; sound_focus(); }
      return 1;
    }
    if (k == K_UP) {
      if (lhBtn >= 1) { lhBtn = 0; sound_focus(); }
      else { topnav_focus((int)activeModeTab); }
      return 1;
    }
    if (k == K_DOWN) {
      if (lhBtn == 0) { lhBtn = 1; sound_focus(); }
      else { inLh = 0; lhBtn = 0; ensure_visible(); sound_focus(); }
      return 1;
    }
    if (k == K_OK) {
      const LiveHistItem *lh = lh_home_get(lhIdx);
      if (lh && lh->streamUrl[0]) {
        OtvItem it;
        memset(&it, 0, sizeof it);
        snprintf(it.title, sizeof it.title, "%s", lh->title);
        snprintf(it.category, sizeof it.category, "%s", lh->category);
        snprintf(it.logo, sizeof it.logo, "%s", lh->logo);
        snprintf(it.streamUrl, sizeof it.streamUrl, "%s", lh->streamUrl);
        it.streamId = lh->streamId;
        it.isXtream = 1;
        if (lhBtn == 2 && !lh->isFav) {
          lh_remove_recent(lh->streamUrl);
          toast("Removed from Recents", 1800, "LIVE");
          int rem = lh_home_count();
          if (rem == 0) { inLh = 0; lhBtn = 0; }
          else if (lhIdx >= rem) { lhIdx = rem - 1; }
          lhBtn = 0;
          sound_play(SND_TAB);
          return 1;
        }
        if (lhBtn == 1) {
          int fav = lh_toggle_fav(&it, lh->streamUrl);
          toast(fav ? "Added to Favourites" : "Removed from Favourites", 1800, "FAV");
          int rem = lh_home_count();
          if (rem == 0) { inLh = 0; lhBtn = 0; }
          else if (lhIdx >= rem) { lhIdx = rem - 1; }
          lhBtn = 0;
          sound_play(SND_TAB);
          return 1;
        }
        player_play_item(&it, NULL, 0, 0);
        sound_play(SND_PLAY);
      }
      return 1;
    }
    return 0;
  }

  if (inCw && cwN > 0) {
    if (cwIdx >= cwN) cwIdx = cwN - 1;
    if (k == K_LONG_OK) {
      cwBtn = (cwBtn == 0) ? 2 : 0; /* Hold OK jumps straight to Details (or toggles actions) */
      sound_focus();
      return 1;
    }
    if (k == K_LEFT) {
      if (cwBtn == 3) { cwBtn = 2; sound_focus(); }
      else if (cwBtn == 2) { cwBtn = 1; sound_focus(); }
      else if (cwIdx > 0) { cwIdx--; cwBtn = 0; sound_focus(); }
      return 1;
    }
    if (k == K_RIGHT) {
      if (cwBtn == 1) { cwBtn = 2; sound_focus(); }
      else if (cwBtn == 2) { cwBtn = 3; sound_focus(); }
      else if (cwIdx + 1 < cwN) { cwIdx++; cwBtn = 0; sound_focus(); }
      return 1;
    }
    if (k == K_UP) {
      if (cwBtn >= 1) { cwBtn = 0; sound_focus(); }
      else { topnav_focus((int)activeModeTab); }
      return 1;
    }
    if (k == K_DOWN) {
      if (cwBtn == 0) { cwBtn = 1; sound_focus(); }
      else { inCw = 0; cwBtn = 0; ensure_visible(); sound_focus(); }
      return 1;
    }
    if (k == K_OK) {
      const OtvCwItem *c = cw_get(cwIdx);
      if (c) {
        OtvItem it;
        memset(&it, 0, sizeof it);
        snprintf(it.title, sizeof it.title, "%s", c->title);
        snprintf(it.logo, sizeof it.logo, "%s", c->logo);
        snprintf(it.streamUrl, sizeof it.streamUrl, "%s", c->streamUrl);
        snprintf(it.category, sizeof it.category, "%s", c->category);
        snprintf(it.releaseDate, sizeof it.releaseDate, "%s", c->releaseDate);
        it.isVod = 1;
        it.isXtream = 1;
        it.isSeries = c->isSeries;
        it.seriesId = c->seriesId;
        it.streamId = c->streamId;
        if (cwBtn == 3) {
          cw_remove(c->streamUrl);
          int rem = cw_count();
          if (rem == 0) { inCw = 0; cwBtn = 0; }
          else if (cwIdx >= rem) { cwIdx = rem - 1; }
          sound_play(SND_TAB);
          return 1;
        }
        if (cwBtn == 2) {
          if (it.isSeries) {
            char *sep = strstr(it.title, " - S");
            if (sep && sep > it.title) *sep = 0;
          }
          app_go(SCR_DETAIL, &it, 0);
          sound_play(SND_PLAY);
          return 1;
        }
        player_play_from_cw(&it, cwBtn == 0 ? c->posSec : 0.0);
        sound_play(SND_PLAY);
      }
      return 1;
    }
    return 0;
  }

  if (k == K_UP) {
    if (focusIdx < 4) {
      if (cwN > 0) {
        inCw = 1;
        cwBtn = 0;
        if (cwIdx >= cwN) cwIdx = cwN - 1;
        targetScrollY = 0.0f;
        sound_focus();
        return 1;
      }
      if (lhN > 0) {
        inLh = 1;
        if (lhIdx >= lhN) lhIdx = lhN - 1;
        targetScrollY = 0.0f;
        sound_focus();
        return 1;
      }
      topnav_focus((int)activeModeTab);
      return 1;
    }
    focusIdx -= 4;
    ensure_visible();
    sound_focus();
    return 1;
  }
  if (k == K_DOWN) {
    if (focusIdx + 4 < n) {
      focusIdx += 4;
      ensure_visible();
      sound_focus();
    } else if (focusIdx / 4 < (n - 1) / 4) {
      focusIdx = n - 1;
      ensure_visible();
      sound_focus();
    }
    return 1;
  }
  if (k == K_RIGHT) {
    if (focusIdx % 4 < 3 && focusIdx + 1 < n) { focusIdx++; sound_focus(); }
    return 1;
  }
  if (k == K_LEFT) {
    if (focusIdx % 4 > 0) { focusIdx--; sound_focus(); }
    return 1;
  }
  if (k == K_OK) {
    BrowseParams bp = {0};
    if (activeModeTab == TAB_FREE) {
      const FreeFeedDef *f = m3u_feed_get(focusIdx);
      if (f) {
        bp.kind = BROWSE_FREE_M3U;
        bp.feedIndex = focusIdx;
        snprintf(bp.title, sizeof bp.title, "%s", f->name);
        browser_open(&bp);
      }
    } else if (activeModeTab == TAB_LIVE) {
      bp.kind = BROWSE_XTREAM_LIVE;
      snprintf(bp.section, sizeof bp.section, "%s", LIVE_CARDS[focusIdx].section);
      snprintf(bp.title, sizeof bp.title, "%s", LIVE_CARDS[focusIdx].title);
      browser_open(&bp);
    } else if (activeModeTab == TAB_MOVIES) {
      bp.kind = BROWSE_XTREAM_VOD;
      snprintf(bp.section, sizeof bp.section, "%s", MOVIE_CARDS[focusIdx].section);
      snprintf(bp.title, sizeof bp.title, "%s", MOVIE_CARDS[focusIdx].title);
      browser_open(&bp);
    } else if (activeModeTab == TAB_SERIES) {
      bp.kind = BROWSE_XTREAM_SERIES;
      snprintf(bp.section, sizeof bp.section, "%s", SERIES_CARDS[focusIdx].section);
      snprintf(bp.title, sizeof bp.title, "%s", SERIES_CARDS[focusIdx].title);
      browser_open(&bp);
    }
    sound_play(SND_PLAY);
    return 1;
  }
  return 0;
}

static void home_tick(float dt) {
  scrollY += (targetScrollY - scrollY) * clampf(dt * 12.0f, 0.0f, 1.0f);
}

static void home_draw(void) {
  int n = current_card_count();
  if (focusIdx >= n) focusIdx = 0;

  int cwN = home_cw_visible() ? cw_count() : 0;
  if (cwN == 0) { inCw = 0; cwBtn = 0; }
  int lhN = home_lh_visible() ? lh_home_count() : 0;
  if (lhN == 0) inLh = 0;
  float catOff = 0.0f;
  if (cwN > 0) {
    float cyHdr = 140.0f - scrollY;
    if (cyHdr > 80.0f && cyHdr < SB_H) {
      text_draw("Continue Watching", 72.0f, cyHdr, 30, 700, RGB(248, 250, 252), 0.0f, 0, ALIGN_LEFT);
    }
    int startIdx = (cwIdx >= 4) ? cwIdx - 3 : 0;
    int endIdx = startIdx + 4;
    if (endIdx > cwN) endIdx = cwN;
    float cwW = 415.0f, cwH = 178.0f, cwGap = 36.0f, cwX0 = 72.0f, cwY = 188.0f - scrollY;
    if (cwY + cwH > 90.0f && cwY < SB_H) {
      for (int i = startIdx; i < endIdx; i++) {
        const OtvCwItem *c = cw_get(i);
        if (!c) continue;
        int col = i - startIdx;
        float x = cwX0 + col * (cwW + cwGap);
        int focCard = (inCw && !topNav.active && cwIdx == i && cwBtn == 0);
        int focAny  = (inCw && !topNav.active && cwIdx == i);
        gfx_rrect(x, cwY, cwW, cwH, 18.0f, RGB(22, 30, 46));
        if (c->logo[0]) {
          GLuint tex = img_get_shaped(c->logo, 96, 134, 10.0f, 1);
          if (tex) gfx_image(tex, x + 12.0f, cwY + 12.0f, 96.0f, 134.0f, 0.0f, RGB(255, 255, 255), 0.0f, 0.0f, 1.0f, 1.0f);
        }
        text_draw(c->title, x + 122.0f, cwY + 26.0f, 22, 700, RGB(248, 250, 252), 0, cwW - 138.0f, ALIGN_LEFT);
        int mins = (int)(c->posSec / 60.0);
        char sub[48];
        snprintf(sub, sizeof sub, "%d min watched", mins > 0 ? mins : 1);
        text_draw(sub, x + 122.0f, cwY + 66.0f, 17, 500, RGBA(148, 163, 184, 230), 0, cwW - 138.0f, ALIGN_LEFT);

        float pct = (c->durSec > 10.0) ? clampf((float)(c->posSec / c->durSec), 0.03f, 1.0f) : 0.25f;
        gfx_rrect(x + 122.0f, cwY + 132.0f, cwW - 140.0f, 6.0f, 3.0f, RGBA(255, 255, 255, 35));
        gfx_rrect(x + 122.0f, cwY + 132.0f, (cwW - 140.0f) * pct, 6.0f, 3.0f, ACC);

        if (focCard) {
          gfx_ring(x - 3.0f, cwY - 3.0f, cwW + 6.0f, cwH + 6.0f, 20.0f, 3.5f, ACC);
        }
        if (focAny) {
          float by = cwY + cwH + 10.0f, bh = 38.0f;
          float gap = 8.0f;
          float b1w = cwW * 0.36f, b2w = cwW * 0.31f, b3w = cwW - b1w - b2w - gap * 2.0f;
          float b2x = x + b1w + gap, b3x = b2x + b2w + gap;
          int focB1 = (cwBtn == 1), focB2 = (cwBtn == 2), focB3 = (cwBtn == 3);
          gfx_rrect(x, by, b1w, bh, 12.0f, focB1 ? ACC : RGBA(255, 255, 255, 26));
          text_draw("Restart", x + b1w * 0.5f, by + 9.0f, 16, 700,
                    focB1 ? RGB(10, 14, 24) : RGB(226, 232, 240), 0, 0, ALIGN_CENTER);
          gfx_rrect(b2x, by, b2w, bh, 12.0f, focB2 ? ACC : RGBA(255, 255, 255, 26));
          text_draw("Details", b2x + b2w * 0.5f, by + 9.0f, 16, 700,
                    focB2 ? RGB(10, 14, 24) : RGB(226, 232, 240), 0, 0, ALIGN_CENTER);
          gfx_rrect(b3x, by, b3w, bh, 12.0f, focB3 ? RGB(239, 68, 68) : RGBA(255, 255, 255, 26));
          text_draw("Remove", b3x + b3w * 0.5f, by + 9.0f, 16, 700,
                    focB3 ? RGB(255, 255, 255) : RGB(226, 232, 240), 0, 0, ALIGN_CENTER);
        }
      }
    }
    catOff = 280.0f;
  }

  if (lhN > 0) {
    float lhHdrY = 140.0f - scrollY;
    if (lhHdrY > 80.0f && lhHdrY < SB_H) {
      text_draw("Recent & Favourites", 72.0f, lhHdrY, 30, 700, RGB(248, 250, 252), 0.0f, 0, ALIGN_LEFT);
    }
    int startIdx = (lhIdx >= 4) ? lhIdx - 3 : 0;
    int endIdx = startIdx + 4;
    if (endIdx > lhN) endIdx = lhN;
    float lw = 415.0f, lhH = 166.0f, lGap = 36.0f, lX0 = 72.0f, lY = 188.0f - scrollY;
    if (lY + lhH > 90.0f && lY < SB_H) {
      for (int i = startIdx; i < endIdx; i++) {
        const LiveHistItem *lh = lh_home_get(i);
        if (!lh) continue;
        int col = i - startIdx;
        float x = lX0 + col * (lw + lGap);
        int focCard = (inLh && !topNav.active && lhIdx == i && lhBtn == 0);
        int focAny  = (inLh && !topNav.active && lhIdx == i);
        gfx_rrect(x, lY, lw, lhH, 18.0f, RGB(22, 30, 46));
        if (lh->logo[0]) {
          float asp = 0.0f;
          GLuint tex = img_get(lh->logo, 140, 100, &asp);
          if (tex) {
            float bw = 112.0f, bh = 112.0f, dw = bw, dh = bh;
            if (asp > 0.01f) {
              if (bw / bh > asp) { dh = bh; dw = bh * asp; }
              else { dw = bw; dh = bw / asp; }
            }
            gfx_rrect(x + 14.0f, lY + 27.0f, bw, bh, 12.0f, RGB(12, 16, 26));
            gfx_image(tex, x + 14.0f + (bw - dw) * 0.5f, lY + 27.0f + (bh - dh) * 0.5f, dw, dh, 10.0f, 0xffffffffu, 0, 0, 1, 1);
          }
        }
        const char *tagTxt = lh->isFav ? "\xe2\x98\x85 FAV" : "RECENT";
        uint32_t tagCol = lh->isFav ? RGB(245, 197, 24) : ACC;
        float tagW = text_width(tagTxt, 13, 800, 0) + 16.0f;
        gfx_rrect(x + 142.0f, lY + 24.0f, tagW, 24.0f, 6.0f, RGBA(10, 14, 24, 210));
        gfx_ring(x + 142.0f, lY + 24.0f, tagW, 24.0f, 6.0f, 1.0f, tagCol);
        text_draw(tagTxt, x + 142.0f + tagW * 0.5f, lY + 28.0f, 13, 800, tagCol, 0, 0, ALIGN_CENTER);
        text_draw(lh->title, x + 142.0f, lY + 62.0f, 22, 700, RGB(248, 250, 252), 0, lw - 160.0f, ALIGN_LEFT);
        if (lh->category[0]) {
          text_draw(lh->category, x + 142.0f, lY + 98.0f, 16, 500, RGBA(148, 163, 184, 225), 0, lw - 160.0f, ALIGN_LEFT);
        }
        if (focCard) gfx_ring(x - 3.0f, lY - 3.0f, lw + 6.0f, lhH + 6.0f, 20.0f, 3.5f, ACC);
        else gfx_ring(x, lY, lw, lhH, 18.0f, 1.0f, RGBA(148, 163, 184, 48));
        if (focAny) {
          float by = lY + lhH + 10.0f, bh = 38.0f;
          if (lh->isFav) {
            int focB = (lhBtn == 1);
            gfx_rrect(x, by, lw, bh, 12.0f, focB ? RGB(239, 68, 68) : RGBA(255, 255, 255, 26));
            text_draw("\xe2\x98\x85 Unfavourite", x + lw * 0.5f, by + 9.0f, 17, 700,
                      focB ? RGB(255, 255, 255) : RGB(226, 232, 240), 0, 0, ALIGN_CENTER);
          } else {
            float gap = 10.0f, b1w = lw * 0.54f, b2w = lw - b1w - gap, b2x = x + b1w + gap;
            int focB1 = (lhBtn == 1), focB2 = (lhBtn == 2);
            gfx_rrect(x, by, b1w, bh, 12.0f, focB1 ? ACC : RGBA(255, 255, 255, 26));
            text_draw("\xe2\x98\x86 Favourite", x + b1w * 0.5f, by + 9.0f, 16, 700,
                      focB1 ? RGB(10, 14, 24) : RGB(226, 232, 240), 0, 0, ALIGN_CENTER);
            gfx_rrect(b2x, by, b2w, bh, 12.0f, focB2 ? RGB(239, 68, 68) : RGBA(255, 255, 255, 26));
            text_draw("Remove", b2x + b2w * 0.5f, by + 9.0f, 16, 700,
                      focB2 ? RGB(255, 255, 255) : RGB(226, 232, 240), 0, 0, ALIGN_CENTER);
          }
        }
      }
    }
    catOff = 264.0f;
  }

  const char *heading = (activeModeTab == TAB_FREE) ? "Free Public Web Channels"
    : (activeModeTab == TAB_LIVE) ? "Live TV Categories"
    : (activeModeTab == TAB_MOVIES) ? "Movies & 4K VOD"
    : "TV Series";

  float hy = 144.0f + catOff - scrollY;
  if (hy > 80.0f && hy < SB_H) {
    text_draw(heading, 72.0f, hy, 36, 700, RGB(248, 250, 252), 0.0f, 0, ALIGN_LEFT);
  }

  float cw = 415.0f, ch = 256.0f, gap = 36.0f, rowH = 292.0f, x0 = 72.0f, y0 = 224.0f + catOff;
  for (int i = 0; i < n; i++) {
    int row = i / 4;
    int col = i % 4;
    float x = x0 + col * (cw + gap);
    float y = y0 + row * rowH - scrollY;
    if (y + ch < 160.0f || y > SB_H + 40.0f) continue;

    const char *title = "", *sub = "";
    uint32_t c1 = RGB(37, 99, 235), c2 = RGB(30, 58, 138);
    if (activeModeTab == TAB_FREE) {
      const FreeFeedDef *f = m3u_feed_get(i);
      if (f) {
        title = f->name;
        sub = f->script[0] ? f->script : f->en;
        c1 = f->c1;
        c2 = f->c2;
      }
    } else if (activeModeTab == TAB_LIVE) {
      title = LIVE_CARDS[i].title; sub = LIVE_CARDS[i].sub;
      c1 = LIVE_CARDS[i].c1; c2 = LIVE_CARDS[i].c2;
    } else if (activeModeTab == TAB_MOVIES) {
      title = MOVIE_CARDS[i].title; sub = MOVIE_CARDS[i].sub;
      c1 = MOVIE_CARDS[i].c1; c2 = MOVIE_CARDS[i].c2;
    } else if (activeModeTab == TAB_SERIES) {
      title = SERIES_CARDS[i].title; sub = SERIES_CARDS[i].sub;
      c1 = SERIES_CARDS[i].c1; c2 = SERIES_CARDS[i].c2;
    }

    int focused = (!inCw && !inLh && !topNav.active && focusIdx == i);
    if (focused) gfx_scale_push(1.05f, 1.05f, x + cw * 0.5f, y + ch * 0.5f);
    gfx_rrect_v(x, y, cw, ch, 22.0f, c1, c2);
    if (focused) gfx_ring_out(x, y, cw, ch, 22.0f, 4.0f, RGB(255, 255, 255));
    text_draw(title, x + 28.0f, y + 84.0f, 28, 700, RGB(255, 255, 255), 0.0f, cw - 56.0f, ALIGN_LEFT);
    text_draw(sub, x + 28.0f, y + 132.0f, 20, 500, RGBA(255, 255, 255, 220), 0.0f, cw - 56.0f, ALIGN_LEFT);
    if (focused) gfx_scale_pop();
  }
}

void home_register(void) {
  static Screen sc = {
    .enter = home_enter,
    .key = home_key,
    .tick = home_tick,
    .draw = home_draw
  };
  app_register(SCR_HOME, &sc);
}
