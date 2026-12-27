#include "screens/browser.h"
#include "screens/player.h"
#include "core/app.h"
#include "core/badges.h"
#include "core/catalog.h"
#include "core/ep_watched.h"
#include "core/keys.h"
#include "core/live_history.h"
#include "core/m3u.h"
#include "core/ratings.h"
#include "core/store.h"
#include "core/tmdb.h"
#include "core/xtream.h"
#include "ui/gfx.h"
#include "ui/glass.h"
#include "ui/img.h"
#include "ui/text.h"
#include "ui/sound.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MAX_PILLS 40
#define MAX_POOL 8192
#define FOCUS_CYAN RGB(0, 229, 255)
#define CANVAS_BG  RGB(11, 14, 22)
#define GRID_Y0    204.0f

static void draw_focus_frame(float x, float y, float w, float h, float r) {
  gfx_ring_out(x - 3.0f, y - 3.0f, w + 6.0f, h + 6.0f, r + 3.0f, 5.0f, RGBA(0, 229, 255, 72));
  gfx_ring_out(x, y, w, h, r, 3.5f, FOCUS_CYAN);
  gfx_ring(x, y, w, h, r, 1.5f, RGBA(255, 255, 255, 235));
}

static void draw_card_placeholder(const char *title, float x, float y, float w, float h, float r) {
  gfx_rrect(x, y, w, h, r, RGB(18, 23, 36));
  char mono[4] = "?";
  if (title && *title) {
    mono[0] = (char)toupper((unsigned char)title[0]);
    mono[1] = 0;
  }
  float fsz = h > 300.0f ? 64.0f : 42.0f;
  text_draw(mono, x + w * 0.5f, y + h * 0.5f - fsz * 0.55f, (int)fsz, 800, RGBA(100, 116, 139, 105), 0, 0, ALIGN_CENTER);
}

static BrowseParams curParams;
static OtvItemList curList;
static int loading = 0;
static char errMsg[256];
static unsigned browseGen = 0;
static int catSkip = 0;
static int catMoreLoading = 0;
static int catDone = 0;
static int catRetryActive = 0;
static float catRetryTimer = 0.0f;
static float catRetryElapsed = 0.0f;

static void maybe_load_more_catalog(void);

/* Sub-category pills */
static char pills[MAX_PILLS][128];
static int npills = 0;
static int activePill = 0;
static int focusPill = 0;
static int inPills = 0;
static float pillScrollX = 0.0f;
static float targetPillScrollX = 0.0f;

/* Filtered indices into curList.items */
static int *filtered = NULL;
static int nfiltered = 0;
static int focusIdx = 0;
static float scrollY = 0.0f;
static float targetScrollY = 0.0f;

/* Long-press context menu modal */
static int ctxOpen = 0;
static int ctxRow = 0;
static int ctxTargetIdx = -1;

static void item_watch_key(const OtvItem *it, char *out, size_t cap) {
  if (!it) { if (cap) out[0] = 0; return; }
  if (it->streamUrl[0]) snprintf(out, cap, "%s", it->streamUrl);
  else if (it->isSeries && it->seriesId > 0) snprintf(out, cap, "series:%ld", it->seriesId);
  else snprintf(out, cap, "%s", it->title);
}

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
  xtream_fetch_vod("vod-latest", on_preload_loaded, NULL);
  xtream_fetch_live("live-nba", on_preload_loaded, NULL);
}

static int is_ml_catalog(void);

static void rebuild_filter(void) {
  free(filtered);
  filtered = NULL;
  nfiltered = 0;
  if (curList.count <= 0) return;
  filtered = malloc((size_t)curList.count * sizeof(int));
  if (!filtered) return;

  const char *cat = (!is_ml_catalog() && activePill > 0 && activePill < npills) ? pills[activePill] : NULL;
  for (int i = 0; i < curList.count; i++) {
    if (!cat || strcmp(curList.items[i].category, cat) == 0) {
      filtered[nfiltered++] = i;
    }
  }
  focusIdx = 0;
  scrollY = 0.0f;
  targetScrollY = 0.0f;
}

static const char *const ML_PILL_LABELS[] = {
  "New OTT", "2026", "2025", "Prime", "Netflix", "Hotstar", "ManoramaMAX", "SonyLIV", "ZEE5", "Sun NXT", "Popular", "Top Rated"
};
static const char *const ML_PILL_SECTIONS[] = {
  "ml_new", "ml_2026", "ml_2025", "ml_prime", "ml_netflix", "ml_hotstar", "ml_manorama", "ml_sonyliv", "ml_zee5", "ml_sunnxt", "ml_pop", "ml_top"
};
#define ML_PILL_COUNT 12

static int is_ml_catalog(void) {
  return curParams.kind == BROWSE_CATALOG && strncmp(curParams.section, "ml_", 3) == 0;
}

static void build_pills(void) {
  npills = 0;
  if (is_ml_catalog()) {
    activePill = 0;
    for (int i = 0; i < ML_PILL_COUNT; i++) {
      snprintf(pills[npills++], 128, "%s", ML_PILL_LABELS[i]);
      if (strcmp(curParams.section, ML_PILL_SECTIONS[i]) == 0) activePill = i;
    }
    focusPill = activePill;
    rebuild_filter();
    return;
  }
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
    if (curParams.kind == BROWSE_CATALOG && strncmp(curParams.section, "stremio:", 8) == 0 &&
        err && strcmp(err, "SYNCING") == 0) {
      if (catRetryElapsed < 8.0f) {
        loading = 1;
        catRetryActive = 1;
        catRetryTimer = 0.5f;
        errMsg[0] = 0;
        return;
      }
      catRetryActive = 0;
      snprintf(errMsg, sizeof errMsg, "Catalog addon not found");
      return;
    }
    catRetryActive = 0;
    snprintf(errMsg, sizeof errMsg, "%s", (err && *err) ? err : "Failed to load list");
    return;
  }
  catRetryActive = 0;
  catRetryTimer = 0.0f;
  catRetryElapsed = 0.0f;
  errMsg[0] = 0;
  int isCatAppend = (curParams.kind == BROWSE_CATALOG && curList.count > 0);
  if (isCatAppend) {
    catMoreLoading = 0;
    if (list->count == 0) {
      catDone = 1;
      otv_itemlist_free(list);
      return;
    }
    int added = 0;
    for (int i = 0; i < list->count; i++) {
      const OtvItem *src = &list->items[i];
      int dup = 0;
      if (src->baseId[0]) {
        for (int j = 0; j < curList.count; j++) {
          if (strcmp(curList.items[j].baseId, src->baseId) == 0 &&
              strcmp(curList.items[j].tvgId, src->tvgId) == 0) { dup = 1; break; }
        }
      }
      if (dup) continue;
      if (curList.count >= curList.cap) {
        int newCap = curList.cap > 0 ? curList.cap * 2 : 128;
        OtvItem *ni = realloc(curList.items, (size_t)newCap * sizeof(OtvItem));
        if (!ni) break;
        curList.items = ni;
        curList.cap = newCap;
      }
      curList.items[curList.count++] = *src;
      added++;
    }
    if (added > 0) {
      pool_add_list(list);
      if (!is_ml_catalog()) snprintf(pills[0], 128, "All (%d)", curList.count);
      int *nf = realloc(filtered, (size_t)curList.count * sizeof(int));
      if (nf) {
        filtered = nf;
        const char *cat = (!is_ml_catalog() && activePill > 0 && activePill < npills) ? pills[activePill] : NULL;
        for (int i = curList.count - added; i < curList.count; i++) {
          if (!cat || strcmp(curList.items[i].category, cat) == 0) filtered[nfiltered++] = i;
        }
      }
    }
    otv_itemlist_free(list);
    /* Eagerly prefetch up to 60 items (3 pages) on open so catalogs feel rich immediately. */
    if (curList.count < 60 && !catDone && catSkip < 200) maybe_load_more_catalog();
    return;
  }
  if (curParams.kind == BROWSE_XTREAM_SERIES && !strcmp(curParams.section, "all") && curList.count > 0) {
    int oldCnt = curList.count;
    int need = oldCnt + list->count;
    if (need > curList.cap) {
      int newCap = curList.cap > 0 ? curList.cap : 256;
      while (newCap < need) newCap *= 2;
      OtvItem *ni = realloc(curList.items, (size_t)newCap * sizeof(OtvItem));
      if (ni) { curList.items = ni; curList.cap = newCap; }
    }
    if (curList.cap >= need) {
      memcpy(curList.items + oldCnt, list->items, (size_t)list->count * sizeof(OtvItem));
      curList.count = need;
      pool_add_list(list);
      snprintf(pills[0], 128, "All (%d)", curList.count);
      const char *cat = (activePill > 0 && activePill < npills) ? pills[activePill] : NULL;
      int *nf = realloc(filtered, (size_t)curList.count * sizeof(int));
      if (nf) {
        filtered = nf;
        for (int i = oldCnt; i < curList.count; i++) {
          const char *c = curList.items[i].category;
          if (c && *c && npills < MAX_PILLS) {
            int found = 0;
            for (int j = 1; j < npills; j++) if (strcmp(pills[j], c) == 0) { found = 1; break; }
            if (!found) snprintf(pills[npills++], 128, "%s", c);
          }
          if (!cat || strcmp(c, cat) == 0) filtered[nfiltered++] = i;
        }
      }
      otv_itemlist_free(list);
      return;
    }
  }
  otv_itemlist_free(&curList);
  curList = *list;
  pool_add_list(&curList);
  build_pills();
  if (curParams.kind == BROWSE_CATALOG) {
    catMoreLoading = 0;
    if (curList.count > 0 && curList.count < 60 && !catDone) maybe_load_more_catalog();
  }
}

static void maybe_load_more_catalog(void) {
  if (curParams.kind != BROWSE_CATALOG || loading || catMoreLoading || catDone) return;
  if (catSkip >= 2000) { catDone = 1; return; }
  catSkip += 20;
  catMoreLoading = 1;
  void *tag = (void *)(uintptr_t)browseGen;
  catalog_fetch(curParams.section, catSkip, NULL, on_list_loaded, tag);
}

static void browser_enter(const void *p) {
  if (!p && curList.count > 0) {
    /* Returning via Back from Detail/Player: preserve curList, activePill, focusIdx, and scrollY */
    return;
  }
  browseGen++;
  if (p) curParams = *(const BrowseParams *)p;
  otv_itemlist_free(&curList);
  free(filtered);
  filtered = NULL;
  nfiltered = 0;
  npills = 0;
  inPills = 0;
  errMsg[0] = 0;
  loading = 1;
  scrollY = 0.0f;
  targetScrollY = 0.0f;
  focusIdx = 0;
  ctxOpen = 0;
  ctxRow = 0;
  ctxTargetIdx = -1;
  catSkip = 0;
  catMoreLoading = 0;
  catDone = 0;
  catRetryActive = 0;
  catRetryTimer = 0.0f;
  catRetryElapsed = 0.0f;
  pillScrollX = 0.0f;
  targetPillScrollX = 0.0f;

  void *tag = (void *)(uintptr_t)browseGen;
  if (curParams.kind == BROWSE_FREE_M3U) {
    const FreeFeedDef *f = m3u_feed_get(curParams.feedIndex);
    if (f) m3u_fetch_feed(f, on_list_loaded, tag);
    else { loading = 0; snprintf(errMsg, sizeof errMsg, "Unknown feed"); }
  } else if (curParams.kind == BROWSE_CATALOG) {
    catalog_fetch(curParams.section, 0, NULL, on_list_loaded, tag);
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

static void format_pill_label(const char *raw, char *out, size_t cap) {
  const char *s = raw ? raw : "";
  static const char *const PRE[] = {
    "Malayalam ", "Hindi ", "Tamil ", "Arabic ", "English ", "Spanish ",
    "VOD | IN | ", "VOD | ", "AS | IN | ", "AM | USA | ", NULL
  };
  for (int i = 0; PRE[i]; i++) {
    size_t pl = strlen(PRE[i]);
    if (strncasecmp(s, PRE[i], pl) == 0) { s += pl; break; }
  }
  while (*s == ' ' || *s == '-' || *s == '|') s++;
  snprintf(out, cap, "%s", *s ? s : raw);
  /* Title-case ALL-CAPS words for readability */
  int newWord = 1;
  for (char *p = out; *p; p++) {
    unsigned char c = (unsigned char)*p;
    if (isalpha(c)) {
      *p = (char)(newWord ? toupper(c) : tolower(c));
      newWord = 0;
    } else {
      newWord = (c == ' ' || c == '/' || c == '-' || c == '&');
    }
  }
}

static void strip_card_year(const char *raw, char *out, size_t cap) {
  snprintf(out, cap, "%s", raw ? raw : "");
  size_t n = strlen(out);
  while (n > 0 && out[n - 1] == ' ') out[--n] = 0;
  /* Only strip explicit "(YYYY)" or " - YYYY" release tags; keep titles like "Blade Runner 2099" intact */
  if (n >= 7 && out[n - 1] == ')' && out[n - 6] == '(' &&
      isdigit((unsigned char)out[n - 5]) && isdigit((unsigned char)out[n - 4]) &&
      isdigit((unsigned char)out[n - 3]) && isdigit((unsigned char)out[n - 2])) {
    n -= 6;
    while (n > 0 && (out[n - 1] == ' ' || out[n - 1] == '-')) out[--n] = 0;
    return;
  }
  if (n >= 7 &&
      out[n - 7] == ' ' && out[n - 6] == '-' && out[n - 5] == ' ' &&
      isdigit((unsigned char)out[n - 4]) && isdigit((unsigned char)out[n - 3]) &&
      isdigit((unsigned char)out[n - 2]) && isdigit((unsigned char)out[n - 1])) {
    out[n - 7] = 0;
  }
}

static void ensure_visible(int isPoster) {
  int row = focusIdx / 4;
  float ch = isPoster ? 588.0f : 258.0f;
  float rowH = isPoster ? 626.0f : 290.0f;
  float y = GRID_Y0 + row * rowH;
  if (y + ch - targetScrollY > SB_H - 42.0f) {
    targetScrollY = y + ch - (SB_H - 42.0f);
  } else if (y - targetScrollY < GRID_Y0) {
    targetScrollY = y - GRID_Y0;
  }
  if (targetScrollY < 0.0f) targetScrollY = 0.0f;
}

static int browser_key(int k) {
  int isPoster = (curParams.kind == BROWSE_XTREAM_VOD || curParams.kind == BROWSE_XTREAM_SERIES || curParams.kind == BROWSE_CATALOG);

  if (ctxOpen) {
    if (ctxTargetIdx < 0 || ctxTargetIdx >= nfiltered) {
      ctxOpen = 0;
      return 1;
    }
    const OtvItem *it = &curList.items[filtered[ctxTargetIdx]];
    int isVodOrSer = (it->isVod || it->isSeries);
    int nOpts = isVodOrSer ? 4 : 3;
    if (k == K_BACK) {
      ctxOpen = 0;
      sound_focus();
      return 1;
    }
    if (k == K_UP) {
      if (ctxRow > 0) { ctxRow--; sound_focus(); }
      return 1;
    }
    if (k == K_DOWN) {
      if (ctxRow + 1 < nOpts) { ctxRow++; sound_focus(); }
      return 1;
    }
    if (k == K_OK) {
      ctxOpen = 0;
      if (isVodOrSer) {
        if (ctxRow == 0) {
          if (it->isSeries) app_go(SCR_DETAIL, it, 0);
          else player_play_item(it, NULL, 0, 0);
          sound_play(SND_PLAY);
        } else if (ctxRow == 1) {
          app_go(SCR_DETAIL, it, 0);
          sound_play(SND_PLAY);
        } else if (ctxRow == 2) {
          char wkey[520];
          item_watch_key(it, wkey, sizeof wkey);
          int nw = ep_toggle_watched(wkey);
          toast(nw ? "Marked as Watched" : "Marked as Unwatched", 1800, it->isSeries ? "SERIES" : "MOVIE");
          sound_play(SND_TOGGLE);
        } else {
          sound_focus();
        }
      } else {
        if (ctxRow == 0) {
          player_play_indexed(it, curList.items, filtered, nfiltered, ctxTargetIdx);
          sound_play(SND_PLAY);
        } else if (ctxRow == 1) {
          int fav = lh_toggle_fav(it, it->streamUrl);
          toast(fav ? "Added to Favourites" : "Removed from Favourites", 1800, "LIVE");
          sound_play(SND_TOGGLE);
        } else {
          sound_focus();
        }
      }
      return 1;
    }
    return 1;
  }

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
      else { inPills = 0; topnav_focus((int)activeModeTab); }
      return 1;
    }
    if (k == K_RIGHT) {
      if (focusPill < npills - 1) { focusPill++; sound_focus(); }
      return 1;
    }
    if (k == K_OK) {
      if (is_ml_catalog() && focusPill >= 0 && focusPill < ML_PILL_COUNT) {
        activePill = focusPill;
        snprintf(curParams.section, sizeof curParams.section, "%s", ML_PILL_SECTIONS[focusPill]);
        browseGen++;
        otv_itemlist_free(&curList);
        free(filtered); filtered = NULL; nfiltered = 0;
        errMsg[0] = 0;
        loading = 1;
        catSkip = 0; catMoreLoading = 0; catDone = 0;
        scrollY = 0.0f; targetScrollY = 0.0f; focusIdx = 0;
        catalog_fetch(curParams.section, 0, NULL, on_list_loaded, (void *)(uintptr_t)browseGen);
        sound_play(SND_FILTER);
        return 1;
      }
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
      if (focusIdx >= nfiltered - 16) maybe_load_more_catalog();
    } else if (focusIdx / 4 < (nfiltered - 1) / 4) {
      focusIdx = nfiltered - 1;
      ensure_visible(isPoster);
      sound_focus();
      maybe_load_more_catalog();
    } else {
      maybe_load_more_catalog();
    }
    return 1;
  }
  if (k == K_LEFT) {
    if (focusIdx % 4 > 0) { focusIdx--; sound_focus(); }
    else { topnav_focus((int)activeModeTab); }
    return 1;
  }
  if (k == K_RIGHT) {
    if (focusIdx % 4 < 3 && focusIdx + 1 < nfiltered) { focusIdx++; sound_focus(); }
    return 1;
  }
  if (k == K_LONG_OK && nfiltered > 0) {
    ctxOpen = 1;
    ctxRow = 0;
    ctxTargetIdx = focusIdx;
    sound_focus();
    return 1;
  }
  if (k == K_OK && nfiltered > 0) {
    const OtvItem *it = &curList.items[filtered[focusIdx]];
    if (it->isVod || it->isSeries) {
      app_go(SCR_DETAIL, it, 0);
    } else {
      /* Build compact lineup directly from filtered indices (no 512 cap or temporary OtvItem copy) */
      player_play_indexed(it, curList.items, filtered, nfiltered, focusIdx);
    }
    sound_play(SND_PLAY);
    return 1;
  }
  return 0;
}

static void browser_tick(float dt) {
  scrollY += (targetScrollY - scrollY) * clampf(dt * 12.0f, 0.0f, 1.0f);
  pillScrollX += (targetPillScrollX - pillScrollX) * clampf(dt * 12.0f, 0.0f, 1.0f);
  if (catRetryActive) {
    catRetryElapsed += dt;
    catRetryTimer -= dt;
    if (catRetryTimer <= 0.0f) {
      catRetryTimer = 0.5f;
      if (catRetryElapsed >= 8.0f) {
        catRetryActive = 0;
        loading = 0;
        snprintf(errMsg, sizeof errMsg, "Catalog addon not found");
      } else {
        catalog_fetch(curParams.section, 0, NULL, on_list_loaded, (void *)(uintptr_t)browseGen);
      }
    }
  }
}

static void browser_draw(void) {
  int isPoster = (curParams.kind == BROWSE_XTREAM_VOD || curParams.kind == BROWSE_XTREAM_SERIES || curParams.kind == BROWSE_CATALOG);
  gfx_rect(0, 0, SB_W, SB_H, CANVAS_BG);

  if (loading) {
    const char *msg = catRetryActive ? "Syncing catalogs..."
      : (curParams.kind == BROWSE_XTREAM_SERIES) ? "Fetching series..."
      : (curParams.kind == BROWSE_XTREAM_VOD) ? "Fetching movies..."
      : (curParams.kind == BROWSE_CATALOG) ? "Fetching catalog..."
      : "Fetching channels...";
    text_draw(msg, 104.0f + (SB_W - 104.0f) * 0.5f, SB_H * 0.5f, 28, 600, RGBA(203, 213, 225, 220), 0, 0, ALIGN_CENTER);
  } else if (errMsg[0]) {
    text_draw(errMsg, 104.0f + (SB_W - 104.0f) * 0.5f, SB_H * 0.5f, 26, 600, RGB(248, 113, 113), 0, 900.0f, ALIGN_CENTER);
  } else if (nfiltered == 0) {
    text_draw("No items found in this category.", 104.0f + (SB_W - 104.0f) * 0.5f, SB_H * 0.5f, 26, 600, RGBA(148, 163, 184, 220), 0, 0, ALIGN_CENTER);
  } else {
    /* 4-Column Grid cleared past slim left rail (x >= 104px) */
    float cw = isPoster ? 340.0f : 408.0f;
    float ch = isPoster ? 588.0f : 258.0f;
    float rowH = isPoster ? 626.0f : 290.0f;
    float gap = isPoster ? 64.0f : 40.0f;
    float x0 = isPoster ? 210.0f : 110.0f;
    float y0 = GRID_Y0;

    int maxRow = (nfiltered - 1) / 4;
    int firstRow = (int)((scrollY - 30.0f) / rowH);
    if (firstRow < 0) firstRow = 0;
    int lastRow = (int)((scrollY + SB_H - y0 + rowH) / rowH);
    if (lastRow > maxRow) lastRow = maxRow;

    for (int row = firstRow; row <= lastRow; row++) {
      float y = y0 + row * rowH - scrollY;
      if (y + ch < 176.0f || y > SB_H + 30.0f) continue;

      for (int col = 0; col < 4; col++) {
        int idx = row * 4 + col;
        if (idx >= nfiltered) break;
        float x = x0 + col * (cw + gap);

        const OtvItem *it = &curList.items[filtered[idx]];
        int focused = (!inPills && !topNav.active && focusIdx == idx);
        if (focused) gfx_scale_push(1.06f, 1.06f, x + cw * 0.5f, y + (isPoster ? 250.0f : ch * 0.5f));

        if (isPoster) {
          float imgH = 500.0f;
          int drew = 0;
          gfx_rrect(x, y, cw, imgH, 16.0f, RGB(18, 23, 36));
          if (it->logo[0]) {
            float asp = 0.0f;
            GLuint tex = img_get(it->logo, 340, 500, &asp);
            if (tex) {
              float dw = cw, dh = imgH;
              if (asp > 0.01f) {
                if (cw / imgH > asp) { dh = imgH; dw = imgH * asp; }
                else { dw = cw; dh = cw / asp; }
              }
              float dx = x + (cw - dw) * 0.5f;
              float dy = y + (imgH - dh) * 0.5f;
              gfx_image(tex, dx, dy, dw, dh, 16.0f, 0xffffffffu, 0, 0, 1, 1);
              drew = 1;
            }
          }
          if (!drew) draw_card_placeholder(it->title, x, y, cw, imgH, 16.0f);
          if (focused) {
            draw_focus_frame(x, y, cw, imgH, 16.0f);
          } else {
            gfx_ring(x, y, cw, imgH, 16.0f, 1.0f, RGBA(148, 163, 184, 34));
          }
          if (strcmp(store_get("quality_badges", "on"), "off") != 0) {
            const char *qb = quality_badge_of(it->title, it->category);
            if (qb[0] && strcmp(qb, "SD") != 0 && strcmp(qb, "HD") != 0) {
              float qtw = text_width(qb, 14, 800, 0) + 16.0f;
              float qx = x + 10.0f;
              float qy = y + 10.0f;
              uint32_t qcol = !strcmp(qb, "DV") ? RGB(245, 197, 24)
                            : !strcmp(qb, "4K") ? FOCUS_CYAN
                            : !strcmp(qb, "HDR") ? RGB(52, 211, 153)
                            : RGB(186, 230, 253);
              gfx_rrect(qx, qy, qtw, 26.0f, 7.0f, RGBA(10, 14, 24, 228));
              gfx_ring(qx, qy, qtw, 26.0f, 7.0f, 1.2f, qcol);
              text_draw(qb, qx + qtw * 0.5f, qy + 4.0f, 14, 800, qcol, 0, 0, ALIGN_CENTER);
            }
          }
          if (strcmp(store_get("poster_badges", "off"), "on") == 0) {
            char bTxt[32];
            int bSrc = tmdb_cached_badge(it->title, atoi(it->releaseDate), it->isSeries, bTxt, sizeof bTxt);
            if (bSrc != RATING_SRC_NONE) {
              float btw = text_width(bTxt, 15, 800, 0) + 18.0f;
              float bx = x + cw - btw - 10.0f;
              float by = y + 10.0f;
              uint32_t bcol = (bSrc == RATING_SRC_IMDB) ? RGB(245, 197, 24) : FOCUS_CYAN;
              gfx_rrect(bx, by, btw, 28.0f, 8.0f, RGBA(10, 14, 24, 225));
              gfx_ring(bx, by, btw, 28.0f, 8.0f, 1.2f, bcol);
              text_draw(bTxt, bx + btw * 0.5f, by + 5.0f, 15, 800, bcol, 0, 0, ALIGN_CENTER);
            }
          }
          if (isdigit((unsigned char)it->releaseDate[0]) && isdigit((unsigned char)it->releaseDate[1]) &&
              isdigit((unsigned char)it->releaseDate[2]) && isdigit((unsigned char)it->releaseDate[3])) {
            char yrTxt[8];
            snprintf(yrTxt, sizeof yrTxt, "%.4s", it->releaseDate);
            float ytw = text_width(yrTxt, 14, 800, 0) + 16.0f;
            float yx = x + 10.0f;
            float yy = y + imgH - 36.0f;
            gfx_rrect(yx, yy, ytw, 26.0f, 7.0f, RGBA(10, 14, 24, 210));
            gfx_ring(yx, yy, ytw, 26.0f, 7.0f, 1.0f, RGBA(148, 163, 184, 70));
            text_draw(yrTxt, yx + ytw * 0.5f, yy + 4.0f, 14, 800, RGB(226, 232, 240), 0, 0, ALIGN_CENTER);
          }
          char disp[256];
          strip_card_year(it->title, disp, sizeof disp);
          text_draw_wrapped(disp, x + cw * 0.5f, y + imgH + 14.0f, cw - 8.0f, 2, 26, 700,
                            focused ? RGB(255, 255, 255) : RGB(226, 232, 240), 0, ALIGN_CENTER, 32.0f);
          if (focused) gfx_scale_pop();
        } else {
          gfx_rrect(x, y, cw, ch, 18.0f, RGB(20, 26, 40));
          float imgH = 160.0f;
          gfx_rrect(x + 10.0f, y + 10.0f, cw - 20.0f, imgH, 12.0f, RGB(12, 16, 26));
          int drew = 0;
          if (it->logo[0]) {
            float asp = 0.0f;
            GLuint tex = img_get(it->logo, 388, 152, &asp);
            if (tex) {
              float bw = cw - 20.0f, bh = imgH - 8.0f, dw = bw, dh = bh;
              if (asp > 0.01f) {
                if (bw / bh > asp) { dh = bh; dw = bh * asp; }
                else { dw = bw; dh = bw / asp; }
              }
              gfx_image(tex, x + 10.0f + (bw - dw) * 0.5f, y + 14.0f + (bh - dh) * 0.5f, dw, dh, 10.0f, 0xffffffffu, 0, 0, 1, 1);
              drew = 1;
            }
          }
          if (!drew) draw_card_placeholder(it->title, x + 10.0f, y + 10.0f, cw - 20.0f, imgH, 12.0f);
          if (strcmp(store_get("quality_badges", "on"), "off") != 0) {
            const char *qb = quality_badge_of(it->title, it->category);
            if (qb[0] && strcmp(qb, "SD") != 0 && strcmp(qb, "HD") != 0) {
              float qtw = text_width(qb, 13, 800, 0) + 14.0f;
              float qx = x + cw - qtw - 18.0f;
              float qy = y + 18.0f;
              uint32_t qcol = !strcmp(qb, "DV") ? RGB(245, 197, 24)
                            : !strcmp(qb, "4K") ? FOCUS_CYAN
                            : !strcmp(qb, "HDR") ? RGB(52, 211, 153)
                            : RGB(186, 230, 253);
              gfx_rrect(qx, qy, qtw, 24.0f, 6.0f, RGBA(10, 14, 24, 228));
              gfx_ring(qx, qy, qtw, 24.0f, 6.0f, 1.2f, qcol);
              text_draw(qb, qx + qtw * 0.5f, qy + 4.0f, 13, 800, qcol, 0, 0, ALIGN_CENTER);
            }
          }
          float ty = y + imgH + 20.0f;
          text_draw(it->title, x + 18.0f, ty, 22, 700,
                    focused ? RGB(255, 255, 255) : RGB(241, 245, 249), 0, cw - 36.0f, ALIGN_LEFT);
          if (it->category[0]) {
            text_draw(it->category, x + 18.0f, ty + 32.0f, 16, 500, RGBA(148, 163, 184, 230), 0, cw - 36.0f, ALIGN_LEFT);
          }
          if (focused) {
            draw_focus_frame(x, y, cw, ch, 18.0f);
            gfx_scale_pop();
          } else {
            gfx_ring(x, y, cw, ch, 18.0f, 1.2f, RGBA(148, 163, 184, 46));
          }
        }
      }
    }
  }

  /* Solid obsidian header mask so scrolled cards never overlap title or pills */
  gfx_rect(0, 0, SB_W, 184.0f, CANVAS_BG);

  /* Header (cleared past slim left rail) */
  text_draw(curParams.title[0] ? curParams.title : "Browse", 110.0f, 44.0f, 38, 800, RGB(248, 250, 252), 0, SB_W - 340.0f, ALIGN_LEFT);

  char cntStr[64];
  if (loading) snprintf(cntStr, sizeof cntStr, "Loading...");
  else snprintf(cntStr, sizeof cntStr, "%d items", nfiltered);
  text_draw(cntStr, SB_W - 58.0f, 54.0f, 22, 700, FOCUS_CYAN, 0, 0, ALIGN_RIGHT);

  /* Sub-category pills (clean, horizontally scrollable, prefix-free) */
  if (npills > 0) {
    float viewX0 = 110.0f;
    float viewX1 = SB_W - 58.0f;
    float viewW = viewX1 - viewX0;
    float py = 112.0f;

    float pillX[MAX_PILLS];
    float pillW[MAX_PILLS];
    char pillLbl[MAX_PILLS][128];
    float totalW = 0.0f;
    for (int i = 0; i < npills; i++) {
      if (i == 0 || is_ml_catalog()) snprintf(pillLbl[i], sizeof pillLbl[i], "%s", pills[i]);
      else format_pill_label(pills[i], pillLbl[i], sizeof pillLbl[i]);
      float pw = text_width(pillLbl[i], 21, 700, 0) + 40.0f;
      pillX[i] = totalW;
      pillW[i] = pw;
      totalW += pw + 14.0f;
    }
    if (totalW > 14.0f) totalW -= 14.0f;

    int trackIdx = inPills ? focusPill : activePill;
    if (trackIdx < 0) trackIdx = 0;
    if (trackIdx >= npills) trackIdx = npills - 1;
    float maxScroll = totalW > viewW ? (totalW - viewW + 12.0f) : 0.0f;
    float want = pillX[trackIdx] + pillW[trackIdx] * 0.5f - viewW * 0.5f;
    if (want < 0.0f) want = 0.0f;
    if (want > maxScroll) want = maxScroll;
    targetPillScrollX = want;

    gfx_clip_push(viewX0 - 8.0f, py - 10.0f, viewW + 16.0f, 68.0f);
    gfx_offset_push(-pillScrollX, 0.0f);
    for (int i = 0; i < npills; i++) {
      float px = viewX0 + pillX[i];
      float pw = pillW[i];
      if (px + pw - pillScrollX < viewX0 - 20.0f || px - pillScrollX > viewX1 + 20.0f) continue;
      int isAct = (i == activePill);
      int isFoc = (inPills && !topNav.active && focusPill == i);
      if (isFoc) {
        gfx_scale_push(1.06f, 1.06f, px + pw * 0.5f, py + 23.0f);
        gfx_rrect(px, py, pw, 46.0f, 23.0f, FOCUS_CYAN);
        draw_focus_frame(px, py, pw, 46.0f, 23.0f);
        text_draw(pillLbl[i], px + pw * 0.5f, py + 11.0f, 21, 800, RGB(8, 12, 20), 0, 0, ALIGN_CENTER);
        gfx_scale_pop();
      } else if (isAct) {
        gfx_rrect(px, py, pw, 46.0f, 23.0f, RGBA(0, 229, 255, 44));
        gfx_ring(px, py, pw, 46.0f, 23.0f, 1.8f, FOCUS_CYAN);
        text_draw(pillLbl[i], px + pw * 0.5f, py + 11.0f, 21, 700, RGB(255, 255, 255), 0, 0, ALIGN_CENTER);
      } else {
        gfx_rrect(px, py, pw, 46.0f, 23.0f, RGB(24, 32, 48));
        gfx_ring(px, py, pw, 46.0f, 23.0f, 1.0f, RGBA(148, 163, 184, 55));
        text_draw(pillLbl[i], px + pw * 0.5f, py + 11.0f, 21, 600, RGB(226, 232, 240), 0, 0, ALIGN_CENTER);
      }
    }
    gfx_offset_pop();
    gfx_clip_pop();
  }

  /* Long-press Context Menu Modal */
  if (ctxOpen && ctxTargetIdx >= 0 && ctxTargetIdx < nfiltered) {
    const OtvItem *it = &curList.items[filtered[ctxTargetIdx]];
    int isVodOrSer = (it->isVod || it->isSeries);
    const char *opts[4];
    int nOpts = 0;
    if (isVodOrSer) {
      char wkey[520];
      item_watch_key(it, wkey, sizeof wkey);
      int watched = ep_is_watched(wkey);
      opts[nOpts++] = it->isSeries ? "Open Series" : "Play Now";
      opts[nOpts++] = "View Details";
      opts[nOpts++] = watched ? "Mark as Unwatched" : "Mark as Watched";
      opts[nOpts++] = "Close";
    } else {
      int fav = lh_is_fav(it->streamUrl);
      opts[nOpts++] = "Watch Now";
      opts[nOpts++] = fav ? "Remove from Favourites" : "Add to Favourites";
      opts[nOpts++] = "Close";
    }

    gfx_rect(0, 0, SB_W, SB_H, RGBA(4, 7, 14, 188));
    float mw = 560.0f;
    float mh = 136.0f + nOpts * 76.0f;
    float mx = 76.0f + (SB_W - 76.0f - mw) * 0.5f;
    float my = (SB_H - mh) * 0.5f;
    gfx_rrect(mx, my, mw, mh, 24.0f, RGB(15, 20, 32));
    gfx_ring(mx, my, mw, mh, 24.0f, 1.5f, RGBA(148, 163, 184, 72));

    const char *kindLbl = it->isSeries ? "SERIES" : it->isVod ? "MOVIE" : "LIVE TV";
    text_draw(kindLbl, mx + 32.0f, my + 24.0f, 14, 800, FOCUS_CYAN, 0, 0, ALIGN_LEFT);
    text_draw(it->title, mx + 32.0f, my + 48.0f, 26, 800, RGB(255, 255, 255), 0, mw - 64.0f, ALIGN_LEFT);
    gfx_rect(mx + 32.0f, my + 96.0f, mw - 64.0f, 1.0f, RGBA(148, 163, 184, 48));

    float ry = my + 116.0f;
    for (int i = 0; i < nOpts; i++) {
      int foc = (ctxRow == i);
      float rx = mx + 28.0f, rw = mw - 56.0f, rh = 60.0f;
      if (foc) {
        gfx_rrect(rx, ry, rw, rh, 14.0f, FOCUS_CYAN);
        draw_focus_frame(rx, ry, rw, rh, 14.0f);
        text_draw(opts[i], rx + 24.0f, ry + 17.0f, 22, 800, RGB(8, 12, 20), 0, rw - 48.0f, ALIGN_LEFT);
      } else {
        gfx_rrect(rx, ry, rw, rh, 14.0f, RGBA(26, 34, 52, 220));
        gfx_ring(rx, ry, rw, rh, 14.0f, 1.0f, RGBA(148, 163, 184, 40));
        text_draw(opts[i], rx + 24.0f, ry + 17.0f, 22, 600, RGB(226, 232, 240), 0, rw - 48.0f, ALIGN_LEFT);
      }
      ry += 76.0f;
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
