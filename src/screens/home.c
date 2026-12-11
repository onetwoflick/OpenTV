#include "core/app.h"
#include "core/keys.h"
#include "core/m3u.h"
#include "screens/browser.h"
#include "ui/gfx.h"
#include "ui/text.h"
#include "ui/sound.h"
#include <stdio.h>

typedef struct {
  const char *title;
  const char *sub;
  const char *section;
  uint32_t c1, c2;
} HomeCard;

static const HomeCard LIVE_CARDS[] = {
  { "MALAYALAM LIVE", "News, Entertainment & Movies", "malayalam", RGB(229, 57, 53), RGB(183, 28, 28) },
  { "LIVE NBA GAMES", "Live Games & In-Arena Feeds", "nba", RGB(201, 8, 42), RGB(23, 64, 139) },
  { "US SPORTS & ESPN+", "NFL, UFC, MMA & Sports", "us_sports", RGB(5, 150, 105), RGB(6, 95, 70) },
  { "US NEWS", "CNN, FOX, MSNBC & Live News", "us_news", RGB(37, 99, 235), RGB(29, 78, 216) },
  { "TAMIL & SOUTH", "Tamil, Telugu & Kannada Live", "tamil", RGB(13, 148, 136), RGB(17, 94, 89) },
  { "HINDI LIVE", "Hindi News & Entertainment", "hindi", RGB(147, 51, 234), RGB(88, 28, 135) },
  { "US ENTERTAINMENT", "USA Networks & General", "us_entertainment", RGB(234, 88, 12), RGB(154, 52, 18) }
};

static const HomeCard MOVIE_CARDS[] = {
  { "MALAYALAM", "Latest & Classic Malayalam Cinema", "malayalam", RGB(229, 57, 53), RGB(183, 28, 28) },
  { "MALAYALAM DUBBED", "Pan-Indian & Global Dubbed", "malayalam_dubbed", RGB(217, 70, 239), RGB(112, 26, 117) },
  { "TAMIL MOVIES", "Kollywood Hits & Classics", "tamil", RGB(13, 148, 136), RGB(17, 94, 89) },
  { "HINDI MOVIES", "Bollywood Blockbusters", "hindi", RGB(147, 51, 234), RGB(88, 28, 135) },
  { "TELUGU MOVIES", "Tollywood Action & Drama", "telugu", RGB(245, 158, 11), RGB(180, 83, 9) },
  { "KANNADA MOVIES", "Sandalwood Cinema", "kannada", RGB(5, 150, 105), RGB(6, 95, 70) },
  { "ENGLISH MOVIES", "Hollywood & International", "english", RGB(37, 99, 235), RGB(30, 58, 138) },
  { "NEW RELEASES", "Recently Added 2025-2026", "new_releases", RGB(239, 68, 68), RGB(127, 29, 29) },
  { "4K UHD MOVIES", "Ultra HD & HDR Streams", "4k", RGB(14, 165, 233), RGB(3, 105, 161) },
  { "KIDS & FAMILY", "Animation & Family", "kids", RGB(236, 72, 153), RGB(157, 23, 77) },
  { "HORROR", "Thrillers & Horror", "horror", RGB(71, 85, 105), RGB(15, 23, 42) }
};

static const HomeCard SERIES_CARDS[] = {
  { "MALAYALAM SERIES", "Malayalam Web Series & Shows", "malayalam", RGB(229, 57, 53), RGB(183, 28, 28) },
  { "HINDI SERIES", "Hindi Web Series", "hindi", RGB(147, 51, 234), RGB(88, 28, 135) },
  { "ENGLISH SERIES", "Drama, Sci-Fi & Comedy", "english", RGB(37, 99, 235), RGB(30, 58, 138) },
  { "ALL SERIES", "Browse Complete Catalog", "all", RGB(13, 148, 136), RGB(17, 94, 89) }
};

static int focusIdx = 0;
static float scrollY = 0.0f;
static float targetScrollY = 0.0f;

static int current_card_count(void) {
  switch (activeModeTab) {
    case TAB_FREE:   return m3u_feed_count();
    case TAB_LIVE:   return (int)(sizeof LIVE_CARDS / sizeof LIVE_CARDS[0]);
    case TAB_MOVIES: return (int)(sizeof MOVIE_CARDS / sizeof MOVIE_CARDS[0]);
    case TAB_SERIES: return (int)(sizeof SERIES_CARDS / sizeof SERIES_CARDS[0]);
    default:         return m3u_feed_count();
  }
}

static void ensure_visible(void) {
  int row = focusIdx / 4;
  float rowH = 292.0f;
  float y = 224.0f + row * rowH;
  if (y - targetScrollY > SB_H - 320.0f) targetScrollY = y - (SB_H - 320.0f);
  if (y - targetScrollY < 224.0f) targetScrollY = y - 224.0f;
  if (targetScrollY < 0.0f) targetScrollY = 0.0f;
}

static void home_enter(const void *p) {
  (void)p;
  int n = current_card_count();
  if (focusIdx >= n) focusIdx = 0;
  scrollY = 0.0f;
  targetScrollY = 0.0f;
}

static int home_key(int k) {
  int n = current_card_count();
  if (focusIdx >= n) focusIdx = 0;

  if (k == K_UP) {
    if (focusIdx < 4) {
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

  const char *heading = (activeModeTab == TAB_FREE) ? "Free Public Web Channels"
    : (activeModeTab == TAB_LIVE) ? "Live TV Categories"
    : (activeModeTab == TAB_MOVIES) ? "Movies & 4K VOD"
    : "TV Series";

  text_draw(heading, 72.0f, 144.0f, 36, 700, RGB(248, 250, 252), 0.0f, 0, ALIGN_LEFT);

  float cw = 415.0f, ch = 256.0f, gap = 36.0f, rowH = 292.0f, x0 = 72.0f, y0 = 224.0f;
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

    int focused = (!topNav.active && focusIdx == i);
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
