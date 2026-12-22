#include "core/app.h"
#include "core/ep_watched.h"
#include "core/keys.h"
#include "core/live_history.h"
#include "core/httpd.h"
#include "core/json.h"
#include "core/tmdb.h"
#include "core/xtream.h"
#include "screens/browser.h"
#include "screens/player.h"
#include "ui/gfx.h"
#include "ui/glass.h"
#include "ui/img.h"
#include "ui/text.h"
#include "ui/sound.h"
#include <SDL2/SDL.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_RESULTS 120
#define MAX_POOL_PTRS 8192
#define FOCUS_CYAN RGB(0, 229, 255)
#define CANVAS_BG  RGB(11, 14, 22)
#define SEARCH_RES_Y 158.0f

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

static char query[128];
static int inInput = 1;
static int clearBtn = 0; /* 0 = text box focused, 1 = Clear button focused */

/* Per-tab cached indexes: 0=Live TV, 1=Movies, 2=TV Series */
static OtvSearchItem *tabIdx[3] = { NULL, NULL, NULL };
static int tabCount[3] = { 0, 0, 0 };
static int tabLoaded[3] = { 0, 0, 0 };
static int tabLoading[3] = { 0, 0, 0 };

static const OtvItem *poolPtrs[MAX_POOL_PTRS];
static OtvItem results[MAX_RESULTS];
static char resultKeys[MAX_RESULTS][160];
static int scores[MAX_RESULTS];
static int nresults = 0;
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

static TmdbActor topActor;
static int hasActor = 0;
static int actorMatched = 0;
static double nextActorSearchAt = 0;
static unsigned searchGen = 0;
static int phoneSeq = 0;
static int lastSearchTab = -1;

static void strip_card_year(const char *raw, char *out, size_t cap);
static void run_search_now(void);

static int current_tab_kind(void) {
  if (activeModeTab == TAB_LIVE) return 0;
  if (activeModeTab == TAB_MOVIES) return 1;
  if (activeModeTab == TAB_SERIES) return 2;
  return -1;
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
      /* Also append .ts backup for Live TV */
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

static int add_result_scored(const OtvItem *it, const char *dedupKey, int sc) {
  if (!it) return 0;
  char key[160];
  if (dedupKey && dedupKey[0]) {
    snprintf(key, sizeof key, "%s", dedupKey);
  } else {
    char base[144];
    xtream_norm_match_title(it->title, base, sizeof base);
    if (!base[0]) snprintf(base, sizeof base, "%s", it->title);
    if (it->isVod || it->isSeries) {
      snprintf(key, sizeof key, "%s|%s", base, lang_tag_for(it->category, it->title));
    } else {
      snprintf(key, sizeof key, "%s", base);
    }
  }

  for (int i = 0; i < nresults; i++) {
    if (strcmp(resultKeys[i], key) == 0 && results[i].isSeries == it->isSeries) {
      /* Merge alternate stream URL if distinct */
      if (it->streamUrl[0] && results[i].nstreams < 6) {
        int dupUrl = 0;
        for (int u = 0; u < results[i].nstreams; u++) {
          if (strcmp(results[i].streams[u].url, it->streamUrl) == 0) { dupUrl = 1; break; }
        }
        if (!dupUrl) {
          OtvStream *st = &results[i].streams[results[i].nstreams++];
          snprintf(st->url, sizeof st->url, "%s", it->streamUrl);
          snprintf(st->quality, sizeof st->quality, "%s", it->category[0] ? it->category : "Alt");
        }
      }
      /* Upgrade primary metadata/stream if this copy has higher score (e.g. Malayalam / 4K) */
      if (sc > scores[i]) {
        OtvStream saved[6];
        int nsaved = results[i].nstreams;
        memcpy(saved, results[i].streams, sizeof saved);
        results[i] = *it;
        if (nsaved > results[i].nstreams) {
          for (int s = 0; s < nsaved && results[i].nstreams < 6; s++) {
            int exists = 0;
            for (int k = 0; k < results[i].nstreams; k++) {
              if (strcmp(results[i].streams[k].url, saved[s].url) == 0) { exists = 1; break; }
            }
            if (!exists) results[i].streams[results[i].nstreams++] = saved[s];
          }
        }
        scores[i] = sc;
      }
      return 0; /* already in results */
    }
  }
  if (nresults < MAX_RESULTS) {
    results[nresults] = *it;
    snprintf(resultKeys[nresults], sizeof resultKeys[0], "%s", key);
    scores[nresults] = sc;
    nresults++;
    return 1; /* newly added */
  }
  return 0;
}

static void sort_results(void) {
  for (int i = 1; i < nresults; i++) {
    OtvItem it = results[i];
    char key[160];
    snprintf(key, sizeof key, "%s", resultKeys[i]);
    int sc = scores[i];
    int j = i - 1;
    while (j >= 0 && scores[j] < sc) {
      results[j + 1] = results[j];
      snprintf(resultKeys[j + 1], sizeof resultKeys[0], "%s", resultKeys[j]);
      scores[j + 1] = scores[j];
      j--;
    }
    results[j + 1] = it;
    snprintf(resultKeys[j + 1], sizeof resultKeys[0], "%s", key);
    scores[j + 1] = sc;
  }
}

static void on_tab_index(OtvSearchItem *items, int count, void *ud) {
  int kind = (int)(uintptr_t)ud;
  if (kind < 0 || kind > 2) { free(items); return; }
  tabLoading[kind] = 0;
  free(tabIdx[kind]);
  tabIdx[kind] = items;
  tabCount[kind] = count;
  tabLoaded[kind] = 1;
  if (SCR == SCR_SEARCH && current_tab_kind() == kind && strlen(query) >= 2) {
    run_search_now();
  }
}

static void on_actor_credits(const cJSON *credits, void *ud) {
  if ((unsigned)(uintptr_t)ud != searchGen || !credits) return;
  int kind = current_tab_kind();
  if (kind != 1 && kind != 2) return;
  const cJSON *cast = js_arr(credits, "cast");
  if (!cast) return;

  const OtvSearchItem *idx = tabIdx[kind];
  int cnt = tabCount[kind];
  if (!idx || cnt <= 0) return;

  int matched = 0;
  const cJSON *c;
  cJSON_ArrayForEach(c, cast) {
    const char *mt = js_str(c, "media_type", "");
    if (kind == 1 && !strcmp(mt, "tv")) continue;
    if (kind == 2 && !strcmp(mt, "movie")) continue;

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
        OtvItem tmp;
        search_item_to_otv(&idx[i], &tmp);
        if (add_result_scored(&tmp, NULL, 150 + category_bonus(idx[i].category))) {
          matched++;
        }
      }
    }
  }
  sort_results();
  actorMatched += matched;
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

static void run_search_now(void) {
  nresults = 0;
  focusIdx = 0;
  scrollY = 0.0f;
  targetScrollY = 0.0f;
  hasActor = 0;
  actorMatched = 0;
  nextActorSearchAt = 0;
  lastSearchTab = (int)activeModeTab;

  if (strlen(query) < 2) return;

  char nq[128];
  xtream_norm_match_title(query, nq, sizeof nq);
  if (!nq[0]) {
    size_t j = 0;
    for (size_t i = 0; query[i] && j + 1 < sizeof nq; i++) {
      if (isalnum((unsigned char)query[i])) nq[j++] = (char)tolower((unsigned char)query[i]);
    }
    nq[j] = 0;
  }

  int kind = current_tab_kind();
  if (kind >= 0 && tabIdx[kind] && tabCount[kind] > 0) {
    const OtvSearchItem *idx = tabIdx[kind];
    int cnt = tabCount[kind];
    size_t nql = strlen(nq);
    for (int i = 0; i < cnt; i++) {
      const OtvSearchItem *s = &idx[i];
      int sc = 0;
      if (nq[0] && strcmp(s->normTitle, nq) == 0) sc = 1000;
      else if (nq[0] && strncmp(s->normTitle, nq, nql) == 0) sc = 700;
      else if (ci_word_match(s->title, query)) sc = 550;
      else if (nq[0] && strlen(nq) >= 3 && strstr(s->normTitle, nq) != NULL) sc = 400;
      else if (all_tokens_match(s->title, query)) sc = 300;
      else if (ci_contains(s->title, query)) sc = 250;

      if (sc > 0) {
        OtvItem tmp;
        search_item_to_otv(s, &tmp);
        add_result_scored(&tmp, NULL, sc + category_bonus(s->category));
      }
    }
  } else if (activeModeTab == TAB_FREE) {
    int total = browser_search_pool(poolPtrs, MAX_POOL_PTRS);
    for (int i = 0; i < total; i++) {
      const OtvItem *it = poolPtrs[i];
      if (it->isXtream) continue;
      if (ci_contains(it->title, query) || ci_contains(it->category, query)) {
        add_result_scored(it, NULL, 200);
      }
    }
  }

  sort_results();
  if (kind == 1 || kind == 2) {
    nextActorSearchAt = app_now() + 0.35;
  }
}

void search_typed(const char *u) {
  if (!u || !*u) return;
  if (u[0] == '\b' || (unsigned char)u[0] == 127) {
    pop_utf8(query);
    if (!query[0]) clearBtn = 0;
    run_search_now();
    return;
  }
  size_t cur = strlen(query);
  size_t add = strlen(u);
  if (cur + add < sizeof query) {
    strcat(query, u);
    run_search_now();
  }
}

static void search_enter(const void *params) {
  int kind = current_tab_kind();
  if (kind >= 0 && !tabLoaded[kind] && !tabLoading[kind]) {
    tabLoading[kind] = 1;
    xtream_fetch_tab_search(kind, on_tab_index, (void *)(uintptr_t)kind);
  }
  phoneSeq = httpd_typed(0, NULL, 0);
  clearBtn = 0;
  ctxOpen = 0;
  ctxRow = 0;
  ctxTargetIdx = -1;
  if (params && *(const char *)params) {
    snprintf(query, sizeof query, "%s", (const char *)params);
    inInput = 0;
    SDL_StopTextInput();
    run_search_now();
    return;
  }
  /* Search memory: returning from Detail (Back) preserves query, results, focus, and scroll */
  if (query[0] && nresults > 0) {
    inInput = 0;
    SDL_StopTextInput();
    if (lastSearchTab != (int)activeModeTab) run_search_now();
    return;
  }
  query[0] = 0;
  inInput = 1;
  SDL_StartTextInput();
  run_search_now();
}

static void search_leave(void) {
  SDL_StopTextInput();
}

static void search_text(const char *utf8) {
  search_typed(utf8);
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
  return hasActor && (actorMatched > 0 || (topActor.profileUrl[0] && nresults < 5));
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
  if (ctxOpen) {
    if (ctxTargetIdx < 0 || ctxTargetIdx >= nresults) {
      ctxOpen = 0;
      return 1;
    }
    const OtvItem *it = &results[ctxTargetIdx];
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
          player_play_item(it, NULL, 0, 0);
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

  if (k == K_DEL) {
    pop_utf8(query);
    if (!query[0]) clearBtn = 0;
    run_search_now();
    return 1;
  }

  if (k == K_BACK) {
    if (inInput && SDL_IsTextInputActive()) {
      SDL_StopTextInput();
      if (nresults > 0) {
        inInput = 0;
        clearBtn = 0;
        return 1;
      }
    }
    app_back();
    return 1;
  }

  if (inInput) {
    if (k == K_UP) {
      SDL_StopTextInput();
      clearBtn = 0;
      topnav_focus(TAB_SEARCH);
      return 1;
    }
    if (k == K_RIGHT && clearBtn == 0 && query[0]) {
      SDL_StopTextInput();
      clearBtn = 1;
      sound_focus();
      return 1;
    }
    if (k == K_LEFT) {
      if (clearBtn == 1) {
        clearBtn = 0;
        SDL_StartTextInput();
        sound_focus();
      } else {
        SDL_StopTextInput();
        topnav_focus(TAB_SEARCH);
      }
      return 1;
    }
    if (k == K_DOWN) {
      SDL_StopTextInput();
      clearBtn = 0;
      if (nresults > 0) {
        inInput = 0;
        focusIdx = 0;
        sound_focus();
      }
      return 1;
    }
    if (k == K_OK) {
      if (clearBtn == 1) {
        query[0] = 0;
        clearBtn = 0;
        run_search_now();
        SDL_StartTextInput();
        sound_play(SND_TAB);
        return 1;
      }
      if (!SDL_IsScreenKeyboardShown(SDL_GetKeyboardFocus())) SDL_StartTextInput();
      return 1;
    }
    return 1;
  }

  /* Grid navigation */
  if (k == K_UP) {
    if (focusIdx < 4) {
      inInput = 1;
      clearBtn = 0;
      SDL_StopTextInput();
      sound_focus();
      return 1;
    }
    focusIdx -= 4;
    ensure_visible();
    sound_focus();
    return 1;
  }
  if (k == K_DOWN && focusIdx + 4 < nresults) {
    focusIdx += 4;
    ensure_visible();
    sound_focus();
    return 1;
  }
  if (k == K_LEFT) {
    if (focusIdx % 4 > 0) { focusIdx--; sound_focus(); }
    else { topnav_focus(TAB_SEARCH); }
    return 1;
  }
  if (k == K_RIGHT && focusIdx % 4 < 3 && focusIdx + 1 < nresults) { focusIdx++; sound_focus(); return 1; }
  if (k == K_LONG_OK && nresults > 0) {
    ctxOpen = 1;
    ctxRow = 0;
    ctxTargetIdx = focusIdx;
    sound_focus();
    return 1;
  }
  if (k == K_OK && nresults > 0) {
    const OtvItem *it = &results[focusIdx];
    if (it->isVod || it->isSeries) app_go(SCR_DETAIL, it, 0);
    else player_play_item(it, NULL, 0, 0);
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
    run_search_now();
  }
  if (nextActorSearchAt > 0 && app_now() >= nextActorSearchAt) {
    nextActorSearchAt = 0;
    if (strlen(query) >= 2) {
      searchGen++;
      tmdb_search_actor(query, on_actor_cb, (void *)(uintptr_t)searchGen);
    }
  }
}

static void search_draw(void) {
  float resY = SEARCH_RES_Y;
  int kind = current_tab_kind();
  int isLoading = (kind >= 0 && tabLoading[kind]);
  gfx_rect(0, 0, SB_W, SB_H, CANVAS_BG);

  int showActor = show_actor_banner();

  /* TMDB Actor Spotlight Banner (scrolls cleanly with results, clears left rail) */
  if (showActor) {
    float ax = 110.0f, ay = resY - scrollY, aw = SB_W - 168.0f, ah = 132.0f;
    if (ay + ah > 130.0f && ay < SB_H) {
      glass_draw(ax, ay, aw, ah, 20.0f, 1.0f, 0, 0, NULL);
      if (topActor.profileUrl[0]) {
        float asp = 0.0f;
        GLuint atex = img_get(topActor.profileUrl, 100, 100, &asp);
        if (atex) gfx_image(atex, ax + 18.0f, ay + 16.0f, 100.0f, 100.0f, 50.0f, 0xffffffffu, 0, 0, 1, 1);
      }
      char actorHdr[192];
      const char *kindNoun = (kind == 2) ? "shows" : "films";
      if (actorMatched > 0) snprintf(actorHdr, sizeof actorHdr, "%s  (%d %s in catalog)", topActor.name, actorMatched, kindNoun);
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

  if (nresults == 0 && strlen(query) >= 2) {
    text_draw(isLoading ? "Indexing catalog..." : "No matching items found.",
              104.0f + (SB_W - 104.0f) * 0.5f, resY + 80.0f, 24, 500, RGBA(148, 163, 184, 220), 0, 1200.0f, ALIGN_CENTER);
  } else if (nresults > 0) {
    /* 4-Column Borderless Results Grid with strict virtualized row culling */
    float cw = 340.0f, imgH = 500.0f, ch = 588.0f, rowH = 626.0f, gap = 64.0f, x0 = 210.0f;
    int maxRow = (nresults - 1) / 4;
    int firstRow = (int)((scrollY - 30.0f - (showActor ? 156.0f : 0.0f)) / rowH);
    if (firstRow < 0) firstRow = 0;
    int lastRow = (int)((scrollY + SB_H - resY + rowH) / rowH);
    if (lastRow > maxRow) lastRow = maxRow;

    for (int row = firstRow; row <= lastRow; row++) {
      float y = resY + row * rowH - scrollY;
      if (y + ch < 130.0f || y > SB_H + 30.0f) continue;

      for (int col = 0; col < 4; col++) {
        int i = row * 4 + col;
        if (i >= nresults) break;
        float x = x0 + col * (cw + gap);

        const OtvItem *it = &results[i];
        int foc = (!inInput && !topNav.active && focusIdx == i);
        if (foc) gfx_scale_push(1.06f, 1.06f, x + cw * 0.5f, y + imgH * 0.5f);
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
            gfx_image(tex, x + (cw - dw) * 0.5f, y + (imgH - dh) * 0.5f, dw, dh, 16.0f, 0xffffffffu, 0, 0, 1, 1);
            drew = 1;
          }
        }
        if (!drew) draw_card_placeholder(it->title, x, y, cw, imgH, 16.0f);
        if (foc) {
          draw_focus_frame(x, y, cw, imgH, 16.0f);
        } else {
          gfx_ring(x, y, cw, imgH, 16.0f, 1.0f, RGBA(148, 163, 184, 34));
        }
        if (it->isVod || it->isSeries) {
          const char *ltag = lang_tag_for(it->category, it->title);
          if (strcmp(ltag, "ENG") != 0) {
            gfx_rrect(x + cw - 74.0f, y + 10.0f, 64.0f, 28.0f, 8.0f, RGBA(10, 14, 24, 228));
            gfx_ring(x + cw - 74.0f, y + 10.0f, 64.0f, 28.0f, 8.0f, 1.4f, FOCUS_CYAN);
            text_draw(ltag, x + cw - 42.0f, y + 14.0f, 16, 700, RGB(255, 255, 255), 0, 0, ALIGN_CENTER);
          }
        }
        char disp[256];
        strip_card_year(it->title, disp, sizeof disp);
        text_draw_wrapped(disp, x + cw * 0.5f, y + imgH + 14.0f, cw - 8.0f, 2, 26, 700,
                          foc ? RGB(255, 255, 255) : RGB(226, 232, 240), 0, ALIGN_CENTER, 32.0f);
        if (foc) gfx_scale_pop();
      }
    }
  }

  /* Mask scrolled content cleanly above Search Input Pill */
  gfx_rect(0, 0, SB_W, 138.0f, CANVAS_BG);

  /* Search Input Pill + Clear Button (cleared past slim left rail) */
  float sx = 110.0f, sy = 48.0f, sw = SB_W - 168.0f, sh = 68.0f;
  float boxW = query[0] ? (sw - 148.0f) : sw;
  int boxFoc = (inInput && !clearBtn && !topNav.active);
  glass_draw(sx, sy, boxW, sh, 20.0f, 1.0f, boxFoc, 0, NULL);
  if (boxFoc) {
    draw_focus_frame(sx, sy, boxW, sh, 20.0f);
  }
  if (query[0]) {
    text_draw(query, sx + 30.0f, sy + 18.0f, 28, 700, RGB(255, 255, 255), 0, boxW - 260.0f, ALIGN_LEFT);
  } else {
    text_draw("Press OK to open TV keyboard and search...", sx + 30.0f, sy + 18.0f, 26, 500, RGBA(148, 163, 184, 195), 0, boxW - 260.0f, ALIGN_LEFT);
  }

  char cnt[64];
  if (isLoading) snprintf(cnt, sizeof cnt, "Indexing...");
  else snprintf(cnt, sizeof cnt, "%d results", nresults);
  text_draw(cnt, sx + boxW - 24.0f, sy + 20.0f, 22, 700, FOCUS_CYAN, 0, 0, ALIGN_RIGHT);

  if (query[0]) {
    float cx = sx + boxW + 16.0f, cw = 132.0f;
    int focClr = (inInput && clearBtn == 1 && !topNav.active);
    if (focClr) {
      gfx_scale_push(1.06f, 1.06f, cx + cw * 0.5f, sy + sh * 0.5f);
      gfx_rrect(cx, sy, cw, sh, 20.0f, FOCUS_CYAN);
      draw_focus_frame(cx, sy, cw, sh, 20.0f);
      text_draw("Clear", cx + cw * 0.5f, sy + 20.0f, 22, 800, RGB(8, 12, 20), 0, 0, ALIGN_CENTER);
      gfx_scale_pop();
    } else {
      gfx_rrect(cx, sy, cw, sh, 20.0f, RGBA(28, 36, 54, 220));
      gfx_ring(cx, sy, cw, sh, 20.0f, 1.2f, RGBA(148, 163, 184, 55));
      text_draw("Clear", cx + cw * 0.5f, sy + 20.0f, 22, 700, RGB(241, 245, 249), 0, 0, ALIGN_CENTER);
    }
  }

  /* Long-press Context Menu Modal */
  if (ctxOpen && ctxTargetIdx >= 0 && ctxTargetIdx < nresults) {
    const OtvItem *it = &results[ctxTargetIdx];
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
