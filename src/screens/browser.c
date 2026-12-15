#include "screens/browser.h"
#include "screens/player.h"
#include "core/app.h"
#include "core/keys.h"
#include "core/m3u.h"
#include "core/xtream.h"
#include "ui/gfx.h"
#include "ui/glass.h"
#include "ui/img.h"
#include "ui/text.h"
#include "ui/sound.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_PILLS 40
#define MAX_POOL 8192

static BrowseParams curParams;
static OtvItemList curList;
static int loading = 0;
static char errMsg[256];
static unsigned browseGen = 0;

/* Sub-category pills */
static char pills[MAX_PILLS][128];
static int npills = 0;
static int activePill = 0;
static int focusPill = 0;
static int inPills = 0;

/* Filtered indices into curList.items */
static int *filtered = NULL;
static int nfiltered = 0;
static int focusIdx = 0;
static float scrollY = 0.0f;
static float targetScrollY = 0.0f;

/* Global search pool (accumulates browsed items) */
static OtvItem *poolItems = NULL;
static int poolCount = 0;
static int poolCap = 0;
static uint32_t poolHash[16384];

static uint32_t fnv_pair(const char *a, const char *b) {
  uint32_t h = 2166136261u;
  for (const unsigned char *p = (const unsigned char *)a; *p; p++) { h ^= *p; h *= 16777619u; }
  h ^= 0xffu; h *= 16777619u;
  for (const unsigned char *p = (const unsigned char *)b; *p; p++) { h ^= *p; h *= 16777619u; }
  return h ? h : 1u;
}

static void pool_add_list(const OtvItemList *list) {
  if (!list || list->count <= 0) return;
  if (!poolItems) {
    poolCap = MAX_POOL;
    poolItems = calloc((size_t)poolCap, sizeof(OtvItem));
    if (!poolItems) return;
  }
  for (int i = 0; i < list->count && poolCount < poolCap; i++) {
    uint32_t h = fnv_pair(list->items[i].title, list->items[i].streamUrl);
    uint32_t slot = h & 16383u;
    int dup = 0;
    for (int probe = 0; probe < 16; probe++) {
      uint32_t s = (slot + (uint32_t)probe) & 16383u;
      if (poolHash[s] == 0) { poolHash[s] = h; break; }
      if (poolHash[s] == h) { dup = 1; break; }
    }
    if (!dup) poolItems[poolCount++] = list->items[i];
  }
}

int browser_search_pool(const OtvItem **outPtrs, int max) {
  if (!outPtrs || max <= 0 || !poolItems) return 0;
  int n = poolCount < max ? poolCount : max;
  for (int i = 0; i < n; i++) outPtrs[i] = &poolItems[i];
  return n;
}

static void on_preload_loaded(int ok, const char *err, OtvItemList *list, void *ud) {
  (void)ud; (void)err;
  if (ok && list) {
    pool_add_list(list);
    otv_itemlist_free(list);
  }
}

void browser_preload_search_pool(void) {
  static int preloaded = 0;
  if (preloaded || poolCount > 200) return;
  preloaded = 1;
  xtream_fetch_vod("vod-malayalam", on_preload_loaded, NULL);
  xtream_fetch_vod("vod-south-indian", on_preload_loaded, NULL);
  xtream_fetch_vod("vod-latest", on_preload_loaded, NULL);
  xtream_fetch_live("malayalam", on_preload_loaded, NULL);
  xtream_fetch_live("live-nba", on_preload_loaded, NULL);
  for (int i = 0; i < m3u_feed_count() && i < 2; i++) {
    const FreeFeedDef *f = m3u_feed_get(i);
    if (f) m3u_fetch_feed(f, on_preload_loaded, NULL);
  }
}

static void rebuild_filter(void) {
  free(filtered);
  filtered = NULL;
  nfiltered = 0;
  if (curList.count <= 0) return;
  filtered = malloc((size_t)curList.count * sizeof(int));
  if (!filtered) return;

  const char *cat = (activePill > 0 && activePill < npills) ? pills[activePill] : NULL;
  for (int i = 0; i < curList.count; i++) {
    if (!cat || strcmp(curList.items[i].category, cat) == 0) {
      filtered[nfiltered++] = i;
    }
  }
  focusIdx = 0;
  scrollY = 0.0f;
  targetScrollY = 0.0f;
}

static void build_pills(void) {
  npills = 0;
  snprintf(pills[npills++], 128, "All (%d)", curList.count);
  for (int i = 0; i < curList.count && npills < MAX_PILLS; i++) {
    const char *c = curList.items[i].category;
    if (!c || !*c) continue;
    int found = 0;
    for (int j = 1; j < npills; j++) {
      if (strcmp(pills[j], c) == 0) { found = 1; break; }
    }
    if (!found) snprintf(pills[npills++], 128, "%s", c);
  }
  activePill = 0;
  focusPill = 0;
  inPills = 0;
  rebuild_filter();
}

static void on_list_loaded(int ok, const char *err, OtvItemList *list, void *ud) {
  if ((unsigned)(uintptr_t)ud != browseGen) {
    if (list) otv_itemlist_free(list);
    return;
  }
  loading = 0;
  if (!ok || !list) {
    snprintf(errMsg, sizeof errMsg, "%s", (err && *err) ? err : "Failed to load list");
    return;
  }
  errMsg[0] = 0;
  otv_itemlist_free(&curList);
  curList = *list;
  pool_add_list(&curList);
  build_pills();
}

static void browser_enter(const void *p) {
  browseGen++;
  if (p) curParams = *(const BrowseParams *)p;
  otv_itemlist_free(&curList);
  free(filtered);
  filtered = NULL;
  nfiltered = 0;
  npills = 0;
  errMsg[0] = 0;
  loading = 1;
  scrollY = 0.0f;
  targetScrollY = 0.0f;
  focusIdx = 0;

  void *tag = (void *)(uintptr_t)browseGen;
  if (curParams.kind == BROWSE_FREE_M3U) {
    const FreeFeedDef *f = m3u_feed_get(curParams.feedIndex);
    if (f) m3u_fetch_feed(f, on_list_loaded, tag);
    else { loading = 0; snprintf(errMsg, sizeof errMsg, "Unknown feed"); }
  } else if (curParams.kind == BROWSE_XTREAM_LIVE) {
    xtream_fetch_live(curParams.section, on_list_loaded, tag);
  } else if (curParams.kind == BROWSE_XTREAM_VOD) {
    xtream_fetch_vod(curParams.section, on_list_loaded, tag);
  } else if (curParams.kind == BROWSE_XTREAM_SERIES) {
    xtream_fetch_series(curParams.section, on_list_loaded, tag);
  } else {
    loading = 0;
  }
}

void browser_open(const BrowseParams *p) {
  app_go(SCR_LIVE, p, 0);
}

static void ensure_visible(int isPoster) {
  int row = focusIdx / 4;
  float rowH = isPoster ? 564.0f : 284.0f;
  float y = 264.0f + row * rowH;
  float viewH = SB_H - 280.0f;
  if (y - targetScrollY > viewH - rowH + 140.0f) {
    targetScrollY = y - (viewH - rowH + 140.0f);
  } else if (y - targetScrollY < 264.0f) {
    targetScrollY = y - 264.0f;
  }
  if (targetScrollY < 0.0f) targetScrollY = 0.0f;
}

static int browser_key(int k) {
  int isPoster = (curParams.kind == BROWSE_XTREAM_VOD || curParams.kind == BROWSE_XTREAM_SERIES);

  if (k == K_BACK) {
    app_back();
    return 1;
  }

  if (inPills) {
    if (k == K_UP) {
      inPills = 0;
      topnav_focus((int)activeModeTab);
      return 1;
    }
    if (k == K_DOWN) {
      if (nfiltered > 0) {
        inPills = 0;
        sound_focus();
      }
      return 1;
    }
    if (k == K_LEFT) {
      if (focusPill > 0) { focusPill--; sound_focus(); }
      return 1;
    }
    if (k == K_RIGHT) {
      if (focusPill < npills - 1) { focusPill++; sound_focus(); }
      return 1;
    }
    if (k == K_OK) {
      activePill = focusPill;
      rebuild_filter();
      sound_play(SND_FILTER);
      return 1;
    }
    return 1;
  }

  /* Grid navigation */
  if (k == K_UP) {
    if (focusIdx < 4) {
      if (npills > 1) { inPills = 1; sound_focus(); }
      else topnav_focus((int)activeModeTab);
      return 1;
    }
    focusIdx -= 4;
    ensure_visible(isPoster);
    sound_focus();
    return 1;
  }
  if (k == K_DOWN) {
    if (focusIdx + 4 < nfiltered) {
      focusIdx += 4;
      ensure_visible(isPoster);
      sound_focus();
    } else if (focusIdx / 4 < (nfiltered - 1) / 4) {
      focusIdx = nfiltered - 1;
      ensure_visible(isPoster);
      sound_focus();
    }
    return 1;
  }
  if (k == K_LEFT) {
    if (focusIdx % 4 > 0) { focusIdx--; sound_focus(); }
    return 1;
  }
  if (k == K_RIGHT) {
    if (focusIdx % 4 < 3 && focusIdx + 1 < nfiltered) { focusIdx++; sound_focus(); }
    return 1;
  }
  if (k == K_OK && nfiltered > 0) {
    const OtvItem *it = &curList.items[filtered[focusIdx]];
    if (it->isVod || it->isSeries) {
      app_go(SCR_DETAIL, it, 0);
    } else {
      /* Build compact lineup for Live channel zapping */
      int n = nfiltered < 512 ? nfiltered : 512;
      OtvItem *lineup = malloc((size_t)n * sizeof(OtvItem));
      if (lineup) {
        int pos = 0;
        for (int i = 0; i < n; i++) {
          lineup[i] = curList.items[filtered[i]];
          if (i == focusIdx) pos = i;
        }
        player_play_item(it, lineup, n, pos);
        free(lineup);
      } else {
        player_play_item(it, NULL, 0, 0);
      }
    }
    sound_play(SND_PLAY);
    return 1;
  }
  return 0;
}

static void browser_tick(float dt) {
  scrollY += (targetScrollY - scrollY) * clampf(dt * 12.0f, 0.0f, 1.0f);
}

static void browser_draw(void) {
  int isPoster = (curParams.kind == BROWSE_XTREAM_VOD || curParams.kind == BROWSE_XTREAM_SERIES);

  /* Header */
  text_draw(curParams.title[0] ? curParams.title : "Browse", 72.0f, 128.0f, 36, 700, RGB(248, 250, 252), 0, 0, ALIGN_LEFT);

  char cntStr[64];
  if (loading) snprintf(cntStr, sizeof cntStr, "Loading...");
  else snprintf(cntStr, sizeof cntStr, "%d items", nfiltered);
  text_draw(cntStr, SB_W - 72.0f, 138.0f, 22, 600, ACC, 0, 0, ALIGN_RIGHT);

  /* Sub-category pills */
  if (npills > 0) {
    float px = 72.0f;
    float py = 188.0f;
    for (int i = 0; i < npills; i++) {
      float tw = text_width(pills[i], 19, 600, 0);
      float pw = tw + 36.0f;
      if (px + pw > SB_W - 72.0f) break;
      int isAct = (i == activePill);
      int isFoc = (inPills && !topNav.active && focusPill == i);
      if (isFoc) {
        gfx_rrect(px, py, pw, 44.0f, 22.0f, ACC);
        text_draw(pills[i], px + pw * 0.5f, py + 11.0f, 19, 700, RGB(10, 14, 24), 0, 0, ALIGN_CENTER);
      } else if (isAct) {
        gfx_rrect(px, py, pw, 44.0f, 22.0f, RGBA(56, 189, 248, 60));
        gfx_ring(px, py, pw, 44.0f, 22.0f, 1.5f, ACC);
        text_draw(pills[i], px + pw * 0.5f, py + 11.0f, 19, 700, RGB(255, 255, 255), 0, 0, ALIGN_CENTER);
      } else {
        gfx_rrect(px, py, pw, 44.0f, 22.0f, RGBA(255, 255, 255, 18));
        text_draw(pills[i], px + pw * 0.5f, py + 11.0f, 19, 500, RGBA(203, 213, 225, 220), 0, 0, ALIGN_CENTER);
      }
      px += pw + 12.0f;
    }
  }

  if (loading) {
    text_draw("Fetching channels & movies...", SB_W * 0.5f, SB_H * 0.5f, 28, 600, RGBA(203, 213, 225, 220), 0, 0, ALIGN_CENTER);
    return;
  }
  if (errMsg[0]) {
    text_draw(errMsg, SB_W * 0.5f, SB_H * 0.5f, 26, 600, RGB(248, 113, 113), 0, 900.0f, ALIGN_CENTER);
    return;
  }
  if (nfiltered == 0) {
    text_draw("No items found in this category.", SB_W * 0.5f, SB_H * 0.5f, 26, 600, RGBA(148, 163, 184, 220), 0, 0, ALIGN_CENTER);
    return;
  }

  /* 4-Column Grid (portrait 2:3 cards for posters, 16:9 cards for Live TV) */
  float cw = isPoster ? 330.0f : 415.0f;
  float ch = isPoster ? 532.0f : 252.0f;
  float rowH = isPoster ? 564.0f : 284.0f;
  float gap = isPoster ? 56.0f : 36.0f;
  float x0 = isPoster ? 216.0f : 72.0f;
  float y0 = 264.0f;

  int firstRow = (int)(scrollY / rowH) - 1;
  if (firstRow < 0) firstRow = 0;
  int lastRow = firstRow + 5;

  for (int row = firstRow; row <= lastRow; row++) {
    for (int col = 0; col < 4; col++) {
      int idx = row * 4 + col;
      if (idx >= nfiltered) break;
      float x = x0 + col * (cw + gap);
      float y = y0 + row * rowH - scrollY;
      if (y + ch < 220.0f || y > SB_H + 40.0f) continue;

      const OtvItem *it = &curList.items[filtered[idx]];
      int focused = (!inPills && !topNav.active && focusIdx == idx);
      if (focused) gfx_scale_push(1.04f, 1.04f, x + cw * 0.5f, y + ch * 0.5f);

      /* Card base (vibrant elevated slate surface) */
      gfx_rrect(x, y, cw, ch, 18.0f, RGB(22, 29, 46));

      /* Poster / Logo area (portrait 2:3 for VOD/Series, landscape for Live TV) */
      float imgH = isPoster ? 440.0f : 155.0f;
      gfx_rrect(x + 10.0f, y + 10.0f, cw - 20.0f, imgH, 12.0f, RGB(12, 16, 26));
      if (it->logo[0]) {
        float asp = 0.0f;
        GLuint tex = img_get(it->logo, isPoster ? 320 : 260, isPoster ? 460 : 160, &asp);
        if (tex) {
          float bw = cw - 20.0f;
          float bh = imgH - 8.0f;
          float dw = bw, dh = bh;
          if (asp > 0.01f) {
            if (bw / bh > asp) { dh = bh; dw = bh * asp; }
            else { dw = bw; dh = bw / asp; }
          }
          float dx = x + 10.0f + (bw - dw) * 0.5f;
          float dy = y + 14.0f + (bh - dh) * 0.5f;
          gfx_image(tex, dx, dy, dw, dh, 10.0f, 0xffffffffu, 0, 0, 1, 1);
        }
      }

      /* Text area */
      if (isPoster) {
        text_draw_wrapped(it->title, x + 16.0f, y + imgH + 16.0f, cw - 32.0f, 2, 25, 700, RGB(255, 255, 255), 0, ALIGN_LEFT, 31.0f);
      } else {
        float ty = y + imgH + 22.0f;
        text_draw(it->title, x + 18.0f, ty, 23, 700, RGB(255, 255, 255), 0, cw - 36.0f, ALIGN_LEFT);
        if (it->category[0]) {
          text_draw(it->category, x + 18.0f, ty + 34.0f, 16, 500, RGBA(148, 163, 184, 230), 0, cw - 36.0f, ALIGN_LEFT);
        }
      }

      if (focused) {
        gfx_ring_out(x, y, cw, ch, 18.0f, 4.0f, ACC);
        gfx_scale_pop();
      } else {
        gfx_ring(x, y, cw, ch, 18.0f, 1.5f, RGBA(148, 163, 184, 55));
      }
    }
  }
}

void browser_register(void) {
  static Screen sc = {
    .enter = browser_enter,
    .key = browser_key,
    .tick = browser_tick,
    .draw = browser_draw
  };
  app_register(SCR_LIVE, &sc);
}
