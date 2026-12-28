#include "core/app.h"
#include "core/catalog.h"
#include "core/ep_watched.h"
#include "core/httpd.h"
#include "core/json.h"
#include "core/keys.h"
#include "core/live_history.h"
#include "core/tmdb.h"
#include "core/xtream.h"
#include "screens/browser.h"
#include "screens/player.h"
#include "ui/gfx.h"
#include "ui/glass.h"
#include "ui/img.h"
#include "ui/sound.h"
#include "ui/text.h"
#include <SDL2/SDL.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* Low-RAM unified Search:
   - Mode 0 (IPTV): searches Live TV + Movies + TV Series simultaneously using
     compact 12-byte index hits (materializes OtvItem only for visible/selected cards)
     and loads the 3 Xtream indexes sequentially to avoid peak RAM spikes on TV.
   - Mode 1 (Free & Stremio): searches TMDB /search/multi + enabled Stremio search
     catalog addons + Free M3U pool, streaming late addon replies append-only.
   - Progressive display: shows top 40 closest hits first, expanding +40 on scroll. */

#define MODE_IPTV       0
#define MODE_FREE_STREM 1

#define FILTER_ALL      0
#define FILTER_MOVIES   1
#define FILTER_SERIES   2
#define FILTER_LIVE     3

#define FOCUS_INPUT     0
#define FOCUS_CLEAR     1
#define FOCUS_MODE_BTN  2
#define FOCUS_PILLS     3
#define FOCUS_GRID      4

#define MAX_IPTV_HITS     480
#define MAX_STREMIO_HITS   96
#define MAX_POOL_PTRS    4096
#define BATCH_STEP         40
#define MAX_TMDB_PAGES      4

#define FOCUS_CYAN    RGB(0, 229, 255)
#define CANVAS_BG     RGB(11, 14, 22)
#define SEARCH_HDR_H  244.0f
#define SEARCH_RES_Y  258.0f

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
  text_draw(mono, x + w * 0.5f, y + h * 0.5f - 35.0f, 64, 800, RGBA(100, 116, 139, 105), 0, 0, ALIGN_CENTER);
}

/* Compact 12-byte reference into tabIdx[kind][idx] */
typedef struct {
  int kind;   /* 0=Live, 1=Movies, 2=Series */
  int idx;
  int score;
} IptvHit;

/* Per-tab cached Xtream search indexes: 0=Live TV, 1=Movies, 2=TV Series */
static OtvSearchItem *tabIdx[3] = { NULL, NULL, NULL };
static int tabCount[3] = { 0, 0, 0 };
static int tabLoaded[3] = { 0, 0, 0 };
static int tabLoading[3] = { 0, 0, 0 };

/* Unified IPTV scored hits (compact, dynamic) */
static IptvHit *iptvHits = NULL;
static int niptvHits = 0;
static int iptvCap = 0;

/* Free & Stremio hits (allocated on demand, freed on leave when low RAM) */
static OtvItem *stremHits = NULL;
static int nstremHits = 0;
static char stremKeys[MAX_STREMIO_HITS][160];
static int stremScores[MAX_STREMIO_HITS];
static int stremPending = 0;
static int tmdbPage = 1;
static int tmdbDone = 0;
static int tmdbLoadingMore = 0;
static int stremResultsShown = 0;

/* Filtered view index list pointing into iptvHits or stremHits */
static int *viewIdx = NULL;
static int nview = 0;
static int viewCap = 0;
static int typeCounts[4] = { 0, 0, 0, 0 }; /* All, Movies, Series, Live */
static int visibleLimit = BATCH_STEP;

static char query[128];
static int searchMode = MODE_IPTV;
static int filterPill = FILTER_ALL;
static int focusZone = FOCUS_INPUT;
static int pillFocus = FILTER_ALL;
static int focusIdx = 0;
static float scrollY = 0.0f;
static float targetScrollY = 0.0f;

static double localSearchAt = 0.0;
static double remoteSearchAt = 0.0;
static unsigned searchGen = 0;
static int phoneSeq = 0;
static int lastMode = -1;

/* TMDB Actor spotlight (IPTV mode) */
static TmdbActor topActor;
static int hasActor = 0;
static int actorMatched = 0;

/* Long-press context menu modal */
static int ctxOpen = 0;
static int ctxRow = 0;
static int ctxTargetViewIdx = -1;
static OtvItem ctxItem;

static const OtvItem *poolPtrs[MAX_POOL_PTRS];

static void run_local_search(void);
static void start_remote_search(void);
static void rebuild_view(int resetScroll);
static void kick_next_iptv_index(void);

static void item_watch_key(const OtvItem *it, char *out, size_t cap) {
  if (!it) { if (cap) out[0] = 0; return; }
  if (it->streamUrl[0]) snprintf(out, cap, "%s", it->streamUrl);
  else if (it->isSeries && it->seriesId > 0) snprintf(out, cap, "series:%ld", it->seriesId);
  else snprintf(out, cap, "%s", it->title);
}

static int ci_contains(const char *hay, const char *ndl) {
  if (!hay || !ndl || !*ndl) return 0;
  size_t nl = strlen(ndl);
  for (const char *p = hay; *p; p++) {
    size_t i = 0;
    while (i < nl && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)ndl[i])) i++;
    if (i == nl) return 1;
  }
  return 0;
}

static int ci_word_match(const char *hay, const char *ndl) {
  if (!hay || !ndl || !*ndl) return 0;
  size_t nl = strlen(ndl);
  for (const char *p = hay; *p; p++) {
    if (p == hay || !isalnum((unsigned char)p[-1])) {
      size_t i = 0;
      while (i < nl && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)ndl[i])) i++;
      if (i == nl) return 1;
    }
  }
  return 0;
}

static int all_tokens_match(const char *hay, const char *q) {
  if (!hay || !q || !*q) return 0;
  char buf[128];
  snprintf(buf, sizeof buf, "%s", q);
  int count = 0;
  char *p = buf;
  while (*p) {
    while (*p && isspace((unsigned char)*p)) p++;
    if (!*p) break;
    char *tok = p;
    while (*p && !isspace((unsigned char)*p)) p++;
    if (*p) *p++ = 0;
    if (!ci_contains(hay, tok)) return 0;
    count++;
  }
  return count >= 2;
}

static void pop_utf8(char *buf) {
  size_t n = strlen(buf);
  if (n > 0) {
    n--;
    while (n > 0 && (buf[n] & 0xc0) == 0x80) n--;
    buf[n] = 0;
  }
}

static const char *lang_tag_for(const char *cat, const char *title) {
  if ((cat && ci_contains(cat, "MALAYALAM")) || (title && ci_contains(title, "MALAYALAM"))) return "MAL";
  if ((cat && ci_contains(cat, "TAMIL")) || (title && ci_contains(title, "TAMIL"))) return "TAM";
  if ((cat && ci_contains(cat, "TELUGU")) || (title && ci_contains(title, "TELUGU"))) return "TEL";
  if ((cat && ci_contains(cat, "HINDI")) || (title && ci_contains(title, "HINDI"))) return "HIN";
  if ((cat && ci_contains(cat, "KANNADA")) || (title && ci_contains(title, "KANNADA"))) return "KAN";
  if (cat && (ci_contains(cat, "SOUTH IND") || ci_contains(cat, "| IN |") || ci_contains(cat, "INDIAN"))) return "IND";
  return "ENG";
}

static int category_bonus(const char *cat) {
  if (!cat || !*cat) return 0;
  if (ci_contains(cat, "MALAYALAM")) return 40;
  if (ci_contains(cat, "SOUTH IND")) return 30;
  if (ci_contains(cat, "4K")) return 25;
  if (ci_contains(cat, "NETFLIX")) return 20;
  if (ci_contains(cat, "LATEST") || ci_contains(cat, "NEW")) return 15;
  if (ci_contains(cat, "NBA")) return 20;
  return 0;
}

static void search_item_to_otv(const OtvSearchItem *s, OtvItem *out) {
  memset(out, 0, sizeof *out);
  snprintf(out->title, sizeof out->title, "%s", s->title);
  snprintf(out->rawTitle, sizeof out->rawTitle, "%s", s->title);
  snprintf(out->category, sizeof out->category, "%s", s->category);
  snprintf(out->logo, sizeof out->logo, "%s", s->logo);
  snprintf(out->streamUrl, sizeof out->streamUrl, "%s", s->streamUrl);
  snprintf(out->releaseDate, sizeof out->releaseDate, "%s", s->releaseDate);
  out->streamId = s->streamId;
  out->seriesId = s->seriesId;
  out->isVod = s->isVod;
  out->isSeries = s->isSeries;
  out->isXtream = 1;
  if (s->streamUrl[0]) {
    snprintf(out->streams[0].url, sizeof out->streams[0].url, "%s", s->streamUrl);
    snprintf(out->streams[0].quality, sizeof out->streams[0].quality, "%s",
             s->category[0] ? s->category : "Primary");
    out->nstreams = 1;
    if (!s->isVod && !s->isSeries) {
      const char *m3 = strstr(s->streamUrl, ".m3u8");
      if (m3) {
        size_t pre = (size_t)(m3 - s->streamUrl);
        snprintf(out->streams[1].url, sizeof out->streams[1].url, "%.*s.ts", (int)pre, s->streamUrl);
        snprintf(out->streams[1].quality, sizeof out->streams[1].quality, "MPEG-TS");
        out->nstreams = 2;
      }
    }
  }
}

static int item_filter_kind(int isVod, int isSeries) {
  if (isSeries) return FILTER_SERIES;
  if (isVod) return FILTER_MOVIES;
  return FILTER_LIVE;
}

static int ensure_strem_alloc(void) {
  if (stremHits) return 1;
  stremHits = calloc(MAX_STREMIO_HITS, sizeof(OtvItem));
  return stremHits != NULL;
}

static void free_strem_alloc(void) {
  free(stremHits);
  stremHits = NULL;
  nstremHits = 0;
}

static void iptv_push_hit(int kind, int idx, int score) {
  if (niptvHits >= MAX_IPTV_HITS) {
    /* Replace lowest-scoring tail if better */
    int minPos = 0;
    int minSc = iptvHits[0].score;
    for (int i = 1; i < niptvHits; i++) {
      if (iptvHits[i].score < minSc) { minSc = iptvHits[i].score; minPos = i; }
    }
    if (score > minSc) {
      iptvHits[minPos].kind = kind;
      iptvHits[minPos].idx = idx;
      iptvHits[minPos].score = score;
    }
    return;
  }
  if (niptvHits >= iptvCap) {
    int nc = iptvCap > 0 ? iptvCap * 2 : 128;
    if (nc > MAX_IPTV_HITS) nc = MAX_IPTV_HITS;
    IptvHit *nh = realloc(iptvHits, (size_t)nc * sizeof(IptvHit));
    if (!nh) return;
    iptvHits = nh;
    iptvCap = nc;
  }
  iptvHits[niptvHits].kind = kind;
  iptvHits[niptvHits].idx = idx;
  iptvHits[niptvHits].score = score;
  niptvHits++;
}

static int cmp_iptv_hit(const void *a, const void *b) {
  const IptvHit *ha = a, *hb = b;
  if (hb->score != ha->score) return hb->score - ha->score;
  /* Prefer Movies -> Series -> Live on tie */
  static const int ORD[3] = { 2, 0, 1 };
  return ORD[ha->kind] - ORD[hb->kind];
}

static void view_push(int idx) {
  if (nview >= viewCap) {
    int nc = viewCap > 0 ? viewCap * 2 : 128;
    int *nv = realloc(viewIdx, (size_t)nc * sizeof(int));
    if (!nv) return;
    viewIdx = nv;
    viewCap = nc;
  }
  viewIdx[nview++] = idx;
}

static void norm_query(const char *q, char *out, size_t cap) {
  xtream_norm_match_title(q, out, cap);
  if (!out[0]) {
    size_t j = 0;
    for (size_t i = 0; q[i] && j + 1 < cap; i++) {
      if (isalnum((unsigned char)q[i])) out[j++] = (char)tolower((unsigned char)q[i]);
    }
    out[j] = 0;
  }
}

static int score_title(const char *title, const char *normTitle, const char *q, const char *nq) {
  size_t nql = strlen(nq);
  if (nq[0] && normTitle[0] && strcmp(normTitle, nq) == 0) return 1000;
  if (nq[0] && normTitle[0] && strncmp(normTitle, nq, nql) == 0) return 700;
  if (ci_word_match(title, q)) return 550;
  if (nq[0] && nql >= 3 && normTitle[0] && strstr(normTitle, nq) != NULL) return 400;
  if (all_tokens_match(title, q)) return 300;
  if (ci_contains(title, q)) return 250;
  return 0;
}

/* Sequential IPTV index loading (one at a time to cut peak TV RAM spikes by ~66%) */
static void on_tab_index(OtvSearchItem *items, int count, void *ud) {
  int kind = (int)(uintptr_t)ud;
  if (kind < 0 || kind > 2) { free(items); return; }
  tabLoading[kind] = 0;
  free(tabIdx[kind]);
  tabIdx[kind] = items;
  tabCount[kind] = count;
  tabLoaded[kind] = 1;

  if (SCR == SCR_SEARCH && searchMode == MODE_IPTV) {
    if (strlen(query) >= 2) run_local_search();
    kick_next_iptv_index();
  }
}

static void kick_next_iptv_index(void) {
  if (searchMode != MODE_IPTV) return;
  for (int k = 0; k < 3; k++) if (tabLoading[k]) return;
  /* Prioritize Movies (1), then Series (2), then Live TV (0) */
  static const int ORDER[3] = { 1, 2, 0 };
  for (int i = 0; i < 3; i++) {
    int k = ORDER[i];
    if (!tabLoaded[k] && !tabLoading[k]) {
      tabLoading[k] = 1;
      xtream_fetch_tab_search(k, on_tab_index, (void *)(uintptr_t)k);
      return;
    }
  }
}

static int any_iptv_loading(void) {
  return tabLoading[0] || tabLoading[1] || tabLoading[2];
}

static void rebuild_view(int resetScroll) {
  nview = 0;
  typeCounts[0] = typeCounts[1] = typeCounts[2] = typeCounts[3] = 0;

  if (searchMode == MODE_IPTV) {
    for (int i = 0; i < niptvHits; i++) {
      const IptvHit *h = &iptvHits[i];
      if (h->kind < 0 || h->kind > 2 || !tabIdx[h->kind] || h->idx < 0 || h->idx >= tabCount[h->kind]) continue;
      const OtvSearchItem *s = &tabIdx[h->kind][h->idx];
      int fk = item_filter_kind(s->isVod, s->isSeries);
      typeCounts[FILTER_ALL]++;
      typeCounts[fk]++;
      if (filterPill == FILTER_ALL || filterPill == fk) view_push(i);
    }
  } else if (stremHits) {
    for (int i = 0; i < nstremHits; i++) {
      const OtvItem *it = &stremHits[i];
      int fk = item_filter_kind(it->isVod, it->isSeries);
      typeCounts[FILTER_ALL]++;
      typeCounts[fk]++;
      if (filterPill == FILTER_ALL || filterPill == fk) view_push(i);
    }
  }

  if (resetScroll) {
    focusIdx = 0;
    scrollY = 0.0f;
    targetScrollY = 0.0f;
    visibleLimit = BATCH_STEP;
  } else if (focusIdx >= nview && nview > 0) {
    focusIdx = nview - 1;
  }
  /* Prefetch top 12 visible posters in reading order (bounded RAM) */
  int pf = nview < 12 ? nview : 12;
  for (int i = 0; i < pf; i++) {
    const char *logo = NULL;
    if (searchMode == MODE_IPTV) {
      const IptvHit *h = &iptvHits[viewIdx[i]];
      if (tabIdx[h->kind] && h->idx < tabCount[h->kind]) logo = tabIdx[h->kind][h->idx].logo;
    } else if (stremHits) {
      logo = stremHits[viewIdx[i]].logo;
    }
    if (logo && logo[0]) img_prefetch(logo, 340, 500);
  }
}

static void add_stremio_hit(const OtvItem *it, int sc, int allowReorder) {
  if (!it || !it->title[0] || !ensure_strem_alloc()) return;
  char base[144], key[160];
  if (it->baseId[0]) {
    snprintf(key, sizeof key, "%d:%s", it->isSeries ? 2 : (it->isVod ? 1 : 0), it->baseId);
  } else {
    xtream_norm_match_title(it->title, base, sizeof base);
    if (!base[0]) snprintf(base, sizeof base, "%s", it->title);
    snprintf(key, sizeof key, "%d:%s:%.4s", it->isSeries ? 2 : (it->isVod ? 1 : 0), base, it->releaseDate);
  }
  char titleKey[160];
  xtream_norm_match_title(it->title, base, sizeof base);
  snprintf(titleKey, sizeof titleKey, "%d:%s:%.4s", it->isSeries ? 2 : (it->isVod ? 1 : 0), base[0] ? base : it->title, it->releaseDate);

  for (int i = 0; i < nstremHits; i++) {
    if (strcmp(stremKeys[i], key) == 0 ||
        (it->releaseDate[0] && strcmp(stremKeys[i], titleKey) == 0)) {
      if (!stremHits[i].logo[0] && it->logo[0]) {
        snprintf(stremHits[i].logo, sizeof stremHits[i].logo, "%s", it->logo);
      }
      if (allowReorder && sc > stremScores[i]) stremScores[i] = sc;
      return;
    }
  }
  if (nstremHits >= MAX_STREMIO_HITS) return;
  stremHits[nstremHits] = *it;
  snprintf(stremKeys[nstremHits], sizeof stremKeys[0], "%s", key);
  stremScores[nstremHits] = sc;
  nstremHits++;
}

static void sort_strem_hits(void) {
  for (int i = 1; i < nstremHits; i++) {
    OtvItem it = stremHits[i];
    char key[160];
    snprintf(key, sizeof key, "%s", stremKeys[i]);
    int sc = stremScores[i];
    int j = i - 1;
    while (j >= 0 && stremScores[j] < sc) {
      stremHits[j + 1] = stremHits[j];
      snprintf(stremKeys[j + 1], sizeof stremKeys[0], "%s", stremKeys[j]);
      stremScores[j + 1] = stremScores[j];
      j--;
    }
    stremHits[j + 1] = it;
    snprintf(stremKeys[j + 1], sizeof stremKeys[0], "%s", key);
    stremScores[j + 1] = sc;
  }
}

static void on_tmdb_multi_cb(int ok, const char *err, OtvItemList *list, void *ud) {
  (void)err;
  if ((unsigned)(uintptr_t)ud != searchGen) {
    if (list) otv_itemlist_free(list);
    return;
  }
  tmdbLoadingMore = 0;
  if (stremPending > 0) stremPending--;
  if (!ok || !list) {
    tmdbDone = 1;
    if (list) otv_itemlist_free(list);
    return;
  }
  if (list->count == 0) tmdbDone = 1;
  char nq[128];
  norm_query(query, nq, sizeof nq);
  int isFirstPage = (tmdbPage == 1 && !stremResultsShown);
  for (int i = 0; i < list->count; i++) {
    const OtvItem *it = &list->items[i];
    char nt[128];
    xtream_norm_match_title(it->title, nt, sizeof nt);
    int sc = score_title(it->title, nt, query, nq) + (it->logo[0] ? 50 : 0);
    if (sc < 100) sc = 100;
    add_stremio_hit(it, sc, isFirstPage);
  }
  otv_itemlist_free(list);
  if (isFirstPage) {
    sort_strem_hits();
    stremResultsShown = 1;
    rebuild_view(1);
  } else {
    rebuild_view(0);
  }
}

static void on_stremio_addon_cb(int ok, const char *err, OtvItemList *list, void *ud) {
  (void)err;
  if ((unsigned)(uintptr_t)ud != searchGen) {
    if (list) otv_itemlist_free(list);
    return;
  }
  if (stremPending > 0) stremPending--;
  if (!ok || !list) {
    if (list) otv_itemlist_free(list);
    return;
  }
  char nq[128];
  norm_query(query, nq, sizeof nq);
  /* Append-only once primary results are shown so cards never jump under focus */
  for (int i = 0; i < list->count; i++) {
    const OtvItem *it = &list->items[i];
    char nt[128];
    xtream_norm_match_title(it->title, nt, sizeof nt);
    int sc = score_title(it->title, nt, query, nq);
    if (sc < 100) sc = 100;
    add_stremio_hit(it, sc, !stremResultsShown);
  }
  otv_itemlist_free(list);
  if (!stremResultsShown) {
    sort_strem_hits();
    stremResultsShown = 1;
    rebuild_view(1);
  } else {
    rebuild_view(0);
  }
}

/* Actor credits append strictly at the end so cards never reorder under focus */
static void on_actor_credits(const cJSON *credits, void *ud) {
  if ((unsigned)(uintptr_t)ud != searchGen || !credits || searchMode != MODE_IPTV) return;
  const cJSON *cast = js_arr(credits, "cast");
  if (!cast) return;

  int matched = 0;
  const cJSON *c;
  cJSON_ArrayForEach(c, cast) {
    const char *mt = js_str(c, "media_type", "");
    int isSer = !strcmp(mt, "tv");
    int kind = isSer ? 2 : 1;
    const OtvSearchItem *idx = tabIdx[kind];
    int cnt = tabCount[kind];
    if (!idx || cnt <= 0) continue;

    const char *t1 = js_str(c, "title", "");
    if (!t1[0]) t1 = js_str(c, "name", "");
    const char *t2 = js_str(c, "original_title", "");
    if (!t2[0]) t2 = js_str(c, "original_name", "");

    char n1[128], n2[128];
    xtream_norm_match_title(t1, n1, sizeof n1);
    xtream_norm_match_title(t2, n2, sizeof n2);
    if (strlen(n1) < 3 && strlen(n2) < 3) continue;

    for (int i = 0; i < cnt; i++) {
      if ((n1[0] && strcmp(idx[i].normTitle, n1) == 0) ||
          (n2[0] && strcmp(idx[i].normTitle, n2) == 0)) {
        int dup = 0;
        for (int j = 0; j < niptvHits; j++) {
          if (iptvHits[j].kind == kind && iptvHits[j].idx == i) { dup = 1; break; }
        }
        if (!dup && niptvHits < MAX_IPTV_HITS) {
          iptv_push_hit(kind, i, 150 + category_bonus(idx[i].category));
          matched++;
        }
      }
    }
  }
  if (matched > 0) {
    actorMatched += matched;
    rebuild_view(0);
  }
}

static void on_actor_cb(const TmdbActor *actors, int n, void *ud) {
  if ((unsigned)(uintptr_t)ud != searchGen) return;
  if (actors && n > 0) {
    topActor = actors[0];
    hasActor = 1;
    actorMatched = 0;
    tmdb_actor_credits(topActor.id, on_actor_credits, ud);
  } else {
    hasActor = 0;
    actorMatched = 0;
  }
}

static void run_local_search(void) {
  lastMode = searchMode;
  if (strlen(query) < 2) {
    niptvHits = 0;
    nstremHits = 0;
    hasActor = 0;
    actorMatched = 0;
    stremResultsShown = 0;
    stremPending = 0;
    tmdbPage = 1;
    tmdbDone = 0;
    tmdbLoadingMore = 0;
    searchGen++;
    rebuild_view(1);
    return;
  }

  char nq[128];
  norm_query(query, nq, sizeof nq);

  if (searchMode == MODE_IPTV) {
    niptvHits = 0;
    /* Scan ALL 3 Xtream indexes simultaneously (Movies + Series + Live TV) */
    for (int k = 0; k < 3; k++) {
      const OtvSearchItem *idx = tabIdx[k];
      int cnt = tabCount[k];
      if (!idx || cnt <= 0) continue;
      for (int i = 0; i < cnt; i++) {
        const OtvSearchItem *s = &idx[i];
        int sc = score_title(s->title, s->normTitle, query, nq);
        if (sc > 0) {
          iptv_push_hit(k, i, sc + category_bonus(s->category));
        }
      }
    }
    if (niptvHits > 1) qsort(iptvHits, (size_t)niptvHits, sizeof(IptvHit), cmp_iptv_hit);
    rebuild_view(1);
  } else {
    /* Free & Stremio mode: seed immediately from any Free M3U items in pool */
    nstremHits = 0;
    stremResultsShown = 0;
    int total = browser_search_pool(poolPtrs, MAX_POOL_PTRS);
    for (int i = 0; i < total; i++) {
      const OtvItem *it = poolPtrs[i];
      if (!it || it->isXtream) continue;
      char nt[128];
      xtream_norm_match_title(it->title, nt, sizeof nt);
      int sc = score_title(it->title, nt, query, nq);
      if (sc > 0 || ci_contains(it->category, query)) {
        add_stremio_hit(it, sc > 0 ? sc : 180, 1);
      }
    }
    sort_strem_hits();
    rebuild_view(1);
  }
}

static void start_remote_search(void) {
  if (strlen(query) < 2) return;
  searchGen++;
  void *tag = (void *)(uintptr_t)searchGen;
  if (searchMode == MODE_IPTV) {
    hasActor = 0;
    actorMatched = 0;
    tmdb_search_actor(query, on_actor_cb, tag);
  } else {
    tmdbPage = 1;
    tmdbDone = 0;
    tmdbLoadingMore = 0;
    stremPending = 1 + catalog_search_stremio(query, on_stremio_addon_cb, tag);
    catalog_search_multi(query, 1, on_tmdb_multi_cb, tag);
  }
}

static void schedule_search(void) {
  double now = app_now();
  localSearchAt = now + 0.12;
  remoteSearchAt = now + 0.40;
  if (strlen(query) < 2) {
    localSearchAt = 0.0;
    remoteSearchAt = 0.0;
    run_local_search();
  }
}

static void maybe_load_more(void) {
  if (visibleLimit < nview) {
    visibleLimit += BATCH_STEP;
    return;
  }
  if (searchMode == MODE_FREE_STREM && !tmdbDone && !tmdbLoadingMore &&
      tmdbPage < MAX_TMDB_PAGES && nstremHits < MAX_STREMIO_HITS && strlen(query) >= 2) {
    tmdbPage++;
    tmdbLoadingMore = 1;
    stremPending++;
    catalog_search_multi(query, tmdbPage, on_tmdb_multi_cb, (void *)(uintptr_t)searchGen);
  }
}

void search_typed(const char *u) {
  if (!u || !*u) return;
  if (u[0] == '\b' || (unsigned char)u[0] == 127) {
    pop_utf8(query);
    schedule_search();
    return;
  }
  size_t cur = strlen(query);
  size_t add = strlen(u);
  if (cur + add < sizeof query) {
    strcat(query, u);
    schedule_search();
  }
}

static void switch_mode(int newMode) {
  if (searchMode == newMode) return;
  searchMode = newMode;
  filterPill = FILTER_ALL;
  hasActor = 0;
  actorMatched = 0;
  searchGen++;
  if (searchMode == MODE_IPTV) {
    kick_next_iptv_index();
  }
  if (strlen(query) >= 2) {
    run_local_search();
    start_remote_search();
  } else {
    rebuild_view(1);
  }
  sound_play(SND_FILTER);
}

static void search_enter(const void *params) {
  int wantMode = (activeModeTab == TAB_FREE) ? MODE_FREE_STREM : MODE_IPTV;
  phoneSeq = httpd_typed(0, NULL, 0);
  ctxOpen = 0;
  ctxRow = 0;
  ctxTargetViewIdx = -1;

  if (params && *(const char *)params) {
    searchMode = wantMode;
    filterPill = FILTER_ALL;
    snprintf(query, sizeof query, "%s", (const char *)params);
    focusZone = FOCUS_GRID;
    SDL_StopTextInput();
    if (searchMode == MODE_IPTV) kick_next_iptv_index();
    run_local_search();
    start_remote_search();
    return;
  }
  if (query[0] && nview > 0 && lastMode == wantMode) {
    focusZone = FOCUS_GRID;
    SDL_StopTextInput();
    if (searchMode == MODE_IPTV) kick_next_iptv_index();
    return;
  }
  searchMode = wantMode;
  filterPill = FILTER_ALL;
  query[0] = 0;
  focusZone = FOCUS_INPUT;
  SDL_StartTextInput();
  if (searchMode == MODE_IPTV) kick_next_iptv_index();
  run_local_search();
}

static void search_leave(void) {
  SDL_StopTextInput();
  /* Free unused textures & drop Stremio buffer when leaving Search to protect TV RAM */
  img_release_unused(8);
  if (searchMode == MODE_IPTV) free_strem_alloc();
}

static void search_text(const char *utf8) {
  search_typed(utf8);
}

static void get_view_item(int vIdx, OtvItem *out) {
  memset(out, 0, sizeof *out);
  if (vIdx < 0 || vIdx >= nview) return;
  if (searchMode == MODE_IPTV) {
    const IptvHit *h = &iptvHits[viewIdx[vIdx]];
    if (h->kind >= 0 && h->kind <= 2 && tabIdx[h->kind] && h->idx >= 0 && h->idx < tabCount[h->kind]) {
      search_item_to_otv(&tabIdx[h->kind][h->idx], out);
    }
  } else if (stremHits) {
    *out = stremHits[viewIdx[vIdx]];
  }
}

static void strip_card_year(const char *raw, char *out, size_t cap) {
  snprintf(out, cap, "%s", raw ? raw : "");
  size_t n = strlen(out);
  while (n > 0 && out[n - 1] == ' ') out[--n] = 0;
  if (n >= 7 && out[n - 1] == ')' && out[n - 6] == '(' &&
      isdigit((unsigned char)out[n - 5]) && isdigit((unsigned char)out[n - 4]) &&
      isdigit((unsigned char)out[n - 3]) && isdigit((unsigned char)out[n - 2])) {
    size_t cut = n - 6;
    while (cut > 0 && (out[cut - 1] == ' ' || out[cut - 1] == '-')) cut--;
    if (cut > 0) { out[cut] = 0; return; }
  }
  if (n >= 7 &&
      out[n - 7] == ' ' && out[n - 6] == '-' && out[n - 5] == ' ' &&
      isdigit((unsigned char)out[n - 4]) && isdigit((unsigned char)out[n - 3]) &&
      isdigit((unsigned char)out[n - 2]) && isdigit((unsigned char)out[n - 1])) {
    size_t cut = n - 7;
    if (cut > 0) out[cut] = 0;
  }
}

static int show_actor_banner(void) {
  return searchMode == MODE_IPTV && hasActor && (actorMatched > 0 || (topActor.profileUrl[0] && nview < 5));
}

static int shown_count(void) {
  return nview < visibleLimit ? nview : visibleLimit;
}

static void ensure_visible(void) {
  int row = focusIdx / 4;
  float ch = 588.0f;
  float rowH = 626.0f;
  float base = show_actor_banner() ? (SEARCH_RES_Y + 156.0f) : SEARCH_RES_Y;
  float y = base + row * rowH;
  if (y + ch - targetScrollY > SB_H - 42.0f) {
    targetScrollY = y + ch - (SB_H - 42.0f);
  } else if (y - targetScrollY < SEARCH_RES_Y) {
    targetScrollY = y - SEARCH_RES_Y;
  }
  if (targetScrollY < 0.0f) targetScrollY = 0.0f;
}

static int search_key(int k) {
  int dispCnt = shown_count();

  if (ctxOpen) {
    if (ctxTargetViewIdx < 0 || ctxTargetViewIdx >= nview) { ctxOpen = 0; return 1; }
    int isVodOrSer = (ctxItem.isVod || ctxItem.isSeries);
    int nOpts = isVodOrSer ? 4 : 3;
    if (k == K_BACK) { ctxOpen = 0; sound_focus(); return 1; }
    if (k == K_UP) { if (ctxRow > 0) { ctxRow--; sound_focus(); } return 1; }
    if (k == K_DOWN) { if (ctxRow + 1 < nOpts) { ctxRow++; sound_focus(); } return 1; }
    if (k == K_OK) {
      ctxOpen = 0;
      if (isVodOrSer) {
        if (ctxRow == 0) {
          if (ctxItem.isSeries) app_go(SCR_DETAIL, &ctxItem, 0);
          else player_play_item(&ctxItem, NULL, 0, 0);
          sound_play(SND_PLAY);
        } else if (ctxRow == 1) {
          app_go(SCR_DETAIL, &ctxItem, 0);
          sound_play(SND_PLAY);
        } else if (ctxRow == 2) {
          char wkey[OTV_URL_MAX + 32];
          item_watch_key(&ctxItem, wkey, sizeof wkey);
          int nw = ep_toggle_watched(wkey);
          toast(nw ? "Marked as Watched" : "Marked as Unwatched", 1800, ctxItem.isSeries ? "SERIES" : "MOVIE");
          sound_play(SND_TOGGLE);
        } else sound_focus();
      } else {
        if (ctxRow == 0) { player_play_item(&ctxItem, NULL, 0, 0); sound_play(SND_PLAY); }
        else if (ctxRow == 1) {
          int fav = lh_toggle_fav(&ctxItem, ctxItem.streamUrl);
          toast(fav ? "Added to Favourites" : "Removed from Favourites", 1800, "LIVE");
          sound_play(SND_TOGGLE);
        } else sound_focus();
      }
      return 1;
    }
    return 1;
  }

  if (k == K_DEL) {
    pop_utf8(query);
    if (!query[0] && focusZone == FOCUS_CLEAR) focusZone = FOCUS_INPUT;
    schedule_search();
    return 1;
  }

  if (k == K_BACK) {
    if (focusZone == FOCUS_INPUT && SDL_IsTextInputActive()) {
      SDL_StopTextInput();
      if (dispCnt > 0) { focusZone = FOCUS_GRID; return 1; }
    }
    app_back();
    return 1;
  }

  if (focusZone == FOCUS_INPUT || focusZone == FOCUS_CLEAR || focusZone == FOCUS_MODE_BTN) {
    if (k == K_UP) {
      SDL_StopTextInput();
      topnav_focus(TAB_SEARCH);
      return 1;
    }
    if (k == K_DOWN) {
      SDL_StopTextInput();
      focusZone = FOCUS_PILLS;
      pillFocus = filterPill;
      sound_focus();
      return 1;
    }
    if (k == K_RIGHT) {
      SDL_StopTextInput();
      if (focusZone == FOCUS_INPUT) focusZone = query[0] ? FOCUS_CLEAR : FOCUS_MODE_BTN;
      else if (focusZone == FOCUS_CLEAR) focusZone = FOCUS_MODE_BTN;
      sound_focus();
      return 1;
    }
    if (k == K_LEFT) {
      if (focusZone == FOCUS_MODE_BTN) focusZone = query[0] ? FOCUS_CLEAR : FOCUS_INPUT;
      else if (focusZone == FOCUS_CLEAR) focusZone = FOCUS_INPUT;
      if (focusZone == FOCUS_INPUT) SDL_StartTextInput();
      sound_focus();
      return 1;
    }
    if (k == K_OK) {
      if (focusZone == FOCUS_CLEAR) {
        query[0] = 0;
        focusZone = FOCUS_INPUT;
        schedule_search();
        SDL_StartTextInput();
        sound_play(SND_TAB);
      } else if (focusZone == FOCUS_MODE_BTN) {
        switch_mode(searchMode == MODE_IPTV ? MODE_FREE_STREM : MODE_IPTV);
      } else {
        if (!SDL_IsScreenKeyboardShown(SDL_GetKeyboardFocus())) SDL_StartTextInput();
      }
      return 1;
    }
    return 1;
  }

  if (focusZone == FOCUS_PILLS) {
    if (k == K_UP) {
      focusZone = FOCUS_INPUT;
      SDL_StopTextInput();
      sound_focus();
      return 1;
    }
    if (k == K_DOWN) {
      if (dispCnt > 0) { focusZone = FOCUS_GRID; focusIdx = 0; sound_focus(); }
      return 1;
    }
    if (k == K_LEFT && pillFocus > 0) { pillFocus--; sound_focus(); return 1; }
    if (k == K_RIGHT && pillFocus < 3) { pillFocus++; sound_focus(); return 1; }
    if (k == K_OK) {
      filterPill = pillFocus;
      rebuild_view(1);
      sound_play(SND_FILTER);
      return 1;
    }
    return 1;
  }

  /* Grid navigation */
  if (k == K_UP) {
    if (focusIdx < 4) {
      focusZone = FOCUS_PILLS;
      pillFocus = filterPill;
      sound_focus();
      return 1;
    }
    focusIdx -= 4;
    ensure_visible();
    sound_focus();
    return 1;
  }
  if (k == K_DOWN) {
    if (focusIdx + 4 < dispCnt) {
      focusIdx += 4;
      ensure_visible();
      sound_focus();
      if (focusIdx >= dispCnt - 12) maybe_load_more();
    } else if (focusIdx / 4 < (dispCnt - 1) / 4) {
      focusIdx = dispCnt - 1;
      ensure_visible();
      sound_focus();
      maybe_load_more();
    } else {
      maybe_load_more();
    }
    return 1;
  }
  if (k == K_LEFT) {
    if (focusIdx % 4 > 0) { focusIdx--; sound_focus(); }
    return 1;
  }
  if (k == K_RIGHT && focusIdx % 4 < 3 && focusIdx + 1 < dispCnt) {
    focusIdx++;
    sound_focus();
    return 1;
  }
  if (k == K_LONG_OK && dispCnt > 0) {
    get_view_item(focusIdx, &ctxItem);
    ctxOpen = 1;
    ctxRow = 0;
    ctxTargetViewIdx = focusIdx;
    sound_focus();
    return 1;
  }
  if (k == K_OK && dispCnt > 0) {
    OtvItem it;
    get_view_item(focusIdx, &it);
    if (it.isVod || it.isSeries) app_go(SCR_DETAIL, &it, 0);
    else player_play_item(&it, NULL, 0, 0);
    sound_play(SND_PLAY);
    return 1;
  }
  return 0;
}

static void search_tick(float dt) {
  scrollY += (targetScrollY - scrollY) * clampf(dt * 12.0f, 0.0f, 1.0f);
  char pbuf[128];
  int nseq = httpd_typed(phoneSeq, pbuf, sizeof pbuf);
  if (nseq > phoneSeq) {
    phoneSeq = nseq;
    snprintf(query, sizeof query, "%s", pbuf);
    run_local_search();
    start_remote_search();
    return;
  }
  double now = app_now();
  if (localSearchAt > 0.0 && now >= localSearchAt) {
    localSearchAt = 0.0;
    run_local_search();
  }
  if (remoteSearchAt > 0.0 && now >= remoteSearchAt) {
    remoteSearchAt = 0.0;
    start_remote_search();
  }
}

static void search_draw(void) {
  float resY = SEARCH_RES_Y;
  int dispCnt = shown_count();
  int isLoading = (searchMode == MODE_IPTV) ? any_iptv_loading() : (stremPending > 0);
  gfx_rect(0, 0, SB_W, SB_H, CANVAS_BG);

  int showActor = show_actor_banner();

  /* TMDB Actor Spotlight Banner (IPTV mode) */
  if (showActor) {
    float ax = 56.0f, ay = resY - scrollY, aw = SB_W - 112.0f, ah = 132.0f;
    if (ay + ah > SEARCH_HDR_H && ay < SB_H) {
      glass_draw(ax, ay, aw, ah, 20.0f, 1.0f, 0, 0, NULL);
      if (topActor.profileUrl[0]) {
        float asp = 0.0f;
        GLuint atex = img_get(topActor.profileUrl, 100, 100, &asp);
        if (atex) gfx_image(atex, ax + 18.0f, ay + 16.0f, 100.0f, 100.0f, 50.0f, 0xffffffffu, 0, 0, 1, 1);
      }
      char actorHdr[192];
      if (actorMatched > 0) snprintf(actorHdr, sizeof actorHdr, "%s  (%d matches in catalog)", topActor.name, actorMatched);
      else snprintf(actorHdr, sizeof actorHdr, "%s", topActor.name);
      text_draw(actorHdr, ax + 140.0f, ay + 24.0f, 30, 700, RGB(255, 255, 255), 0, aw - 180.0f, ALIGN_LEFT);
      if (topActor.knownFor[0]) {
        char kf[300];
        snprintf(kf, sizeof kf, "Known for: %s", topActor.knownFor);
        text_draw(kf, ax + 140.0f, ay + 70.0f, 20, 500, FOCUS_CYAN, 0, aw - 180.0f, ALIGN_LEFT);
      }
    }
    resY += 156.0f;
  }

  if (dispCnt == 0 && strlen(query) >= 2) {
    const char *msg = isLoading
      ? (searchMode == MODE_IPTV ? "Searching Movies, Series & Live TV..." : "Searching TMDB & Stremio addons...")
      : "No matching items found.";
    text_draw(msg, SB_W * 0.5f, resY + 80.0f, 24, 500, RGBA(148, 163, 184, 220), 0, 1200.0f, ALIGN_CENTER);
  } else if (dispCnt > 0) {
    float cw = 340.0f, imgH = 500.0f, ch = 588.0f, rowH = 626.0f, gap = 72.0f;
    float x0 = (SB_W - (4.0f * cw + 3.0f * gap)) * 0.5f;
    int maxRow = (dispCnt - 1) / 4;
    int firstRow = (int)((scrollY - 30.0f - (showActor ? 156.0f : 0.0f)) / rowH);
    if (firstRow < 0) firstRow = 0;
    int lastRow = (int)((scrollY + SB_H - resY + rowH) / rowH);
    if (lastRow > maxRow) lastRow = maxRow;

    OtvItem card;
    for (int row = firstRow; row <= lastRow; row++) {
      float y = resY + row * rowH - scrollY;
      if (y + ch < SEARCH_HDR_H || y > SB_H + 30.0f) continue;

      for (int col = 0; col < 4; col++) {
        int i = row * 4 + col;
        if (i >= dispCnt) break;
        float x = x0 + col * (cw + gap);

        get_view_item(i, &card);
        int foc = (focusZone == FOCUS_GRID && !topNav.active && focusIdx == i);
        if (foc) gfx_scale_push(1.06f, 1.06f, x + cw * 0.5f, y + imgH * 0.5f);
        int drew = 0;
        gfx_rrect(x, y, cw, imgH, 16.0f, RGB(18, 23, 36));
        if (card.logo[0]) {
          float asp = 0.0f;
          GLuint tex = img_get(card.logo, 340, 500, &asp);
          if (tex) {
            float dw = cw, dh = imgH;
            if (asp > 0.01f) {
              if (cw / imgH > asp) { dh = imgH; dw = imgH * asp; }
              else { dw = cw; dh = cw / asp; }
            }
            gfx_image(tex, x + (cw - dw) * 0.5f, y + (imgH - dh) * 0.5f, dw, dh, 16.0f, 0xffffffffu, 0, 0, 1, 1);
            drew = 1;
          }
        }
        if (!drew) draw_card_placeholder(card.title, x, y, cw, imgH, 16.0f);
        if (foc) draw_focus_frame(x, y, cw, imgH, 16.0f);
        else gfx_ring(x, y, cw, imgH, 16.0f, 1.0f, RGBA(148, 163, 184, 34));

        /* Top-right language tag for VOD/Series */
        if (card.isVod || card.isSeries) {
          const char *ltag = lang_tag_for(card.category, card.title);
          if (strcmp(ltag, "ENG") != 0) {
            gfx_rrect(x + cw - 74.0f, y + 10.0f, 64.0f, 28.0f, 8.0f, RGBA(10, 14, 24, 228));
            gfx_ring(x + cw - 74.0f, y + 10.0f, 64.0f, 28.0f, 8.0f, 1.4f, FOCUS_CYAN);
            text_draw(ltag, x + cw - 42.0f, y + 14.0f, 16, 700, RGB(255, 255, 255), 0, 0, ALIGN_CENTER);
          }
        }
        /* Bottom-left year badge */
        if (isdigit((unsigned char)card.releaseDate[0]) && isdigit((unsigned char)card.releaseDate[1]) &&
            isdigit((unsigned char)card.releaseDate[2]) && isdigit((unsigned char)card.releaseDate[3])) {
          char yrTxt[8];
          snprintf(yrTxt, sizeof yrTxt, "%.4s", card.releaseDate);
          float ytw = text_width(yrTxt, 14, 800, 0) + 16.0f;
          gfx_rrect(x + 10.0f, y + imgH - 36.0f, ytw, 26.0f, 7.0f, RGBA(10, 14, 24, 215));
          gfx_ring(x + 10.0f, y + imgH - 36.0f, ytw, 26.0f, 7.0f, 1.0f, RGBA(148, 163, 184, 70));
          text_draw(yrTxt, x + 10.0f + ytw * 0.5f, y + imgH - 32.0f, 14, 800, RGB(226, 232, 240), 0, 0, ALIGN_CENTER);
        }
        /* Bottom-right type badge (MOVIE / SERIES / LIVE) */
        const char *tk = card.isSeries ? "SERIES" : card.isVod ? "MOVIE" : "LIVE";
        uint32_t tcol = card.isSeries ? RGB(167, 139, 250) : card.isVod ? FOCUS_CYAN : RGB(248, 113, 113);
        float ttw = text_width(tk, 13, 800, 0) + 16.0f;
        gfx_rrect(x + cw - ttw - 10.0f, y + imgH - 36.0f, ttw, 26.0f, 7.0f, RGBA(10, 14, 24, 224));
        gfx_ring(x + cw - ttw - 10.0f, y + imgH - 36.0f, ttw, 26.0f, 7.0f, 1.2f, tcol);
        text_draw(tk, x + cw - ttw * 0.5f - 10.0f, y + imgH - 31.0f, 13, 800, tcol, 0, 0, ALIGN_CENTER);

        char disp[256];
        strip_card_year(card.title, disp, sizeof disp);
        text_draw_wrapped(disp, x + cw * 0.5f, y + imgH + 14.0f, cw - 8.0f, 2, 26, 700,
                          foc ? RGB(255, 255, 255) : RGB(226, 232, 240), 0, ALIGN_CENTER, 32.0f);
        if (foc) gfx_scale_pop();
      }
    }

    if (visibleLimit < nview || tmdbLoadingMore) {
      float fy = resY + (maxRow + 1) * rowH - scrollY;
      if (fy > SEARCH_HDR_H && fy < SB_H) {
        char fmsg[96];
        if (tmdbLoadingMore) snprintf(fmsg, sizeof fmsg, "Loading more results...");
        else snprintf(fmsg, sizeof fmsg, "Scroll down for more (%d of %d shown)", dispCnt, nview);
        text_draw(fmsg, SB_W * 0.5f, fy + 10.0f, 20, 600, RGBA(148, 163, 184, 220), 0, 0, ALIGN_CENTER);
      }
    }
  }

  /* Header mask */
  gfx_rect(0, 0, SB_W, SEARCH_HDR_H, CANVAS_BG);

  /* Row 1: Search Input + Clear + Mode Toggle Pill (IPTV | Free & Stremio) */
  float sx = 56.0f, sy = 104.0f, sh = 66.0f;
  float modeW = 248.0f;
  float clrW = query[0] ? 124.0f : 0.0f;
  float gapB = 14.0f;
  float boxW = (SB_W - 112.0f) - modeW - gapB - (query[0] ? (clrW + gapB) : 0.0f);

  int boxFoc = (focusZone == FOCUS_INPUT && !topNav.active);
  glass_draw(sx, sy, boxW, sh, 20.0f, 1.0f, boxFoc, 0, NULL);
  if (boxFoc) draw_focus_frame(sx, sy, boxW, sh, 20.0f);
  if (query[0]) {
    text_draw(query, sx + 28.0f, sy + 17.0f, 28, 700, RGB(255, 255, 255), 0, boxW - 240.0f, ALIGN_LEFT);
  } else {
    const char *ph = (searchMode == MODE_IPTV)
      ? "Search Movies, Series & Live TV..."
      : "Search Free TV & Stremio addons...";
    text_draw(ph, sx + 28.0f, sy + 18.0f, 25, 500, RGBA(148, 163, 184, 195), 0, boxW - 240.0f, ALIGN_LEFT);
  }

  char cnt[64];
  if (isLoading && nview == 0) snprintf(cnt, sizeof cnt, "Searching...");
  else if (isLoading) snprintf(cnt, sizeof cnt, "%d+ results", nview);
  else snprintf(cnt, sizeof cnt, "%d results", nview);
  text_draw(cnt, sx + boxW - 24.0f, sy + 20.0f, 20, 700, FOCUS_CYAN, 0, 0, ALIGN_RIGHT);

  float nextX = sx + boxW + gapB;
  if (query[0]) {
    int focClr = (focusZone == FOCUS_CLEAR && !topNav.active);
    if (focClr) {
      gfx_scale_push(1.06f, 1.06f, nextX + clrW * 0.5f, sy + sh * 0.5f);
      gfx_rrect(nextX, sy, clrW, sh, 20.0f, FOCUS_CYAN);
      draw_focus_frame(nextX, sy, clrW, sh, 20.0f);
      text_draw("Clear", nextX + clrW * 0.5f, sy + 19.0f, 22, 800, RGB(8, 12, 20), 0, 0, ALIGN_CENTER);
      gfx_scale_pop();
    } else {
      gfx_rrect(nextX, sy, clrW, sh, 20.0f, RGBA(28, 36, 54, 220));
      gfx_ring(nextX, sy, clrW, sh, 20.0f, 1.2f, RGBA(148, 163, 184, 55));
      text_draw("Clear", nextX + clrW * 0.5f, sy + 19.0f, 22, 700, RGB(241, 245, 249), 0, 0, ALIGN_CENTER);
    }
    nextX += clrW + gapB;
  }

  /* Quick Mode Toggle Pill */
  int focMode = (focusZone == FOCUS_MODE_BTN && !topNav.active);
  const char *modeLbl = (searchMode == MODE_IPTV) ? "Mode: IPTV" : "Mode: Free & Stremio";
  if (focMode) {
    gfx_scale_push(1.06f, 1.06f, nextX + modeW * 0.5f, sy + sh * 0.5f);
    gfx_rrect(nextX, sy, modeW, sh, 20.0f, FOCUS_CYAN);
    draw_focus_frame(nextX, sy, modeW, sh, 20.0f);
    text_draw(modeLbl, nextX + modeW * 0.5f, sy + 20.0f, 20, 800, RGB(8, 12, 20), 0, 0, ALIGN_CENTER);
    gfx_scale_pop();
  } else {
    gfx_rrect(nextX, sy, modeW, sh, 20.0f, RGBA(0, 229, 255, 28));
    gfx_ring(nextX, sy, modeW, sh, 20.0f, 1.5f, FOCUS_CYAN);
    text_draw(modeLbl, nextX + modeW * 0.5f, sy + 20.0f, 20, 700, RGB(241, 245, 249), 0, 0, ALIGN_CENTER);
  }

  /* Row 2: Type Filter Pills (All / Movies / Series / Live TV) */
  static const char *const PILL_NAMES[4] = { "All", "Movies", "Series", "Live TV" };
  float px = 56.0f, py = 184.0f;
  for (int i = 0; i < 4; i++) {
    char lbl[64];
    if (strlen(query) >= 2 && typeCounts[i] > 0) snprintf(lbl, sizeof lbl, "%s (%d)", PILL_NAMES[i], typeCounts[i]);
    else snprintf(lbl, sizeof lbl, "%s", PILL_NAMES[i]);
    float pw = text_width(lbl, 20, 700, 0) + 38.0f;
    int isAct = (filterPill == i);
    int isFoc = (focusZone == FOCUS_PILLS && !topNav.active && pillFocus == i);
    if (isFoc) {
      gfx_scale_push(1.06f, 1.06f, px + pw * 0.5f, py + 22.0f);
      gfx_rrect(px, py, pw, 44.0f, 22.0f, FOCUS_CYAN);
      draw_focus_frame(px, py, pw, 44.0f, 22.0f);
      text_draw(lbl, px + pw * 0.5f, py + 10.0f, 20, 800, RGB(8, 12, 20), 0, 0, ALIGN_CENTER);
      gfx_scale_pop();
    } else if (isAct) {
      gfx_rrect(px, py, pw, 44.0f, 22.0f, RGBA(0, 229, 255, 44));
      gfx_ring(px, py, pw, 44.0f, 22.0f, 1.8f, FOCUS_CYAN);
      text_draw(lbl, px + pw * 0.5f, py + 10.0f, 20, 700, RGB(255, 255, 255), 0, 0, ALIGN_CENTER);
    } else {
      gfx_rrect(px, py, pw, 44.0f, 22.0f, RGB(24, 32, 48));
      gfx_ring(px, py, pw, 44.0f, 22.0f, 1.0f, RGBA(148, 163, 184, 55));
      text_draw(lbl, px + pw * 0.5f, py + 10.0f, 20, 600, RGB(226, 232, 240), 0, 0, ALIGN_CENTER);
    }
    px += pw + 14.0f;
  }

  /* Long-press Context Menu Modal */
  if (ctxOpen && ctxTargetViewIdx >= 0 && ctxTargetViewIdx < nview) {
    int isVodOrSer = (ctxItem.isVod || ctxItem.isSeries);
    const char *opts[4];
    int nOpts = 0;
    if (isVodOrSer) {
      char wkey[OTV_URL_MAX + 32];
      item_watch_key(&ctxItem, wkey, sizeof wkey);
      int watched = ep_is_watched(wkey);
      opts[nOpts++] = ctxItem.isSeries ? "Open Series" : "Play Now";
      opts[nOpts++] = "View Details";
      opts[nOpts++] = watched ? "Mark as Unwatched" : "Mark as Watched";
      opts[nOpts++] = "Close";
    } else {
      int fav = lh_is_fav(ctxItem.streamUrl);
      opts[nOpts++] = "Watch Now";
      opts[nOpts++] = fav ? "Remove from Favourites" : "Add to Favourites";
      opts[nOpts++] = "Close";
    }

    gfx_rect(0, 0, SB_W, SB_H, RGBA(4, 7, 14, 188));
    float mw = 560.0f;
    float mh = 136.0f + nOpts * 76.0f;
    float mx = (SB_W - mw) * 0.5f;
    float my = (SB_H - mh) * 0.5f;
    gfx_rrect(mx, my, mw, mh, 24.0f, RGB(15, 20, 32));
    gfx_ring(mx, my, mw, mh, 24.0f, 1.5f, RGBA(148, 163, 184, 72));

    const char *kindLbl = ctxItem.isSeries ? "SERIES" : ctxItem.isVod ? "MOVIE" : "LIVE TV";
    text_draw(kindLbl, mx + 32.0f, my + 24.0f, 14, 800, FOCUS_CYAN, 0, 0, ALIGN_LEFT);
    text_draw(ctxItem.title, mx + 32.0f, my + 48.0f, 26, 800, RGB(255, 255, 255), 0, mw - 64.0f, ALIGN_LEFT);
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

void search_register(void) {
  static Screen sc = {
    .enter = search_enter,
    .leave = search_leave,
    .key = search_key,
    .tick = search_tick,
    .draw = search_draw,
    .text = search_text
  };
  app_register(SCR_SEARCH, &sc);
}
