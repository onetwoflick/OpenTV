#include "core/app.h"
#include "core/keys.h"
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

static char query[128];
static int inInput = 1;

static const OtvItem *poolPtrs[MAX_POOL_PTRS];
static const OtvItem *results[MAX_RESULTS];
static int scores[MAX_RESULTS];
static int nresults = 0;
static int focusIdx = 0;
static float scrollY = 0.0f;
static float targetScrollY = 0.0f;

static TmdbActor topActor;
static int hasActor = 0;
static int actorMatched = 0;
static double nextActorSearchAt = 0;
static unsigned searchGen = 0;
static int phoneSeq = 0;

static void strip_card_year(const char *raw, char *out, size_t cap);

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

static void norm_cmp(const char *src, char *out, size_t cap) {
  size_t j = 0;
  for (size_t i = 0; src && src[i] && j + 1 < cap; i++) {
    unsigned char c = (unsigned char)src[i];
    if (isalnum(c)) out[j++] = (char)tolower(c);
  }
  out[j] = 0;
}

static void pop_utf8(char *buf) {
  size_t n = strlen(buf);
  if (n > 0) {
    n--;
    while (n > 0 && (buf[n] & 0xc0) == 0x80) n--;
    buf[n] = 0;
  }
}

static void add_result_scored(const OtvItem *it, int sc) {
  if (!it) return;
  for (int i = 0; i < nresults; i++) {
    if (results[i] == it) {
      if (sc > scores[i]) scores[i] = sc;
      return;
    }
  }
  if (nresults < MAX_RESULTS) {
    results[nresults] = it;
    scores[nresults] = sc;
    nresults++;
  }
}

static void sort_results(void) {
  for (int i = 1; i < nresults; i++) {
    const OtvItem *it = results[i];
    int sc = scores[i];
    int j = i - 1;
    while (j >= 0 && scores[j] < sc) {
      results[j + 1] = results[j];
      scores[j + 1] = scores[j];
      j--;
    }
    results[j + 1] = it;
    scores[j + 1] = sc;
  }
}

static void on_actor_credits(const cJSON *credits, void *ud) {
  if ((unsigned)(uintptr_t)ud != searchGen || !credits) return;
  const cJSON *cast = js_arr(credits, "cast");
  if (!cast) return;

  int total = browser_search_pool(poolPtrs, MAX_POOL_PTRS);
  if (total <= 0) return;

  /* Pre-normalize local titles without trailing year for fast matching */
  char (*normPool)[128] = calloc((size_t)total, 128);
  if (!normPool) return;
  for (int i = 0; i < total; i++) {
    char t[256];
    snprintf(t, sizeof t, "%s", poolPtrs[i]->title);
    size_t tl = strlen(t);
    if (tl > 7 && t[tl - 7] == ' ' && t[tl - 6] == '-' && t[tl - 5] == ' ') t[tl - 7] = 0;
    norm_cmp(t, normPool[i], 128);
  }

  int matched = 0;
  const cJSON *c;
  cJSON_ArrayForEach(c, cast) {
    const char *t1 = js_str(c, "title", "");
    const char *t2 = js_str(c, "original_title", "");
    char n1[128], n2[128];
    norm_cmp(t1, n1, sizeof n1);
    norm_cmp(t2, n2, sizeof n2);
    if (strlen(n1) < 3 && strlen(n2) < 3) continue;

    for (int i = 0; i < total; i++) {
      if (!poolPtrs[i]->isVod && !poolPtrs[i]->isSeries) continue;
      if ((n1[0] && !strcmp(normPool[i], n1)) || (n2[0] && !strcmp(normPool[i], n2))) {
        add_result_scored(poolPtrs[i], 100);
        matched++;
      }
    }
  }
  sort_results();
  actorMatched = matched;
  free(normPool);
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
  actorMatched = 0;

  if (strlen(query) < 2) {
    hasActor = 0;
    return;
  }

  int total = browser_search_pool(poolPtrs, MAX_POOL_PTRS);
  char nq[128];
  norm_cmp(query, nq, sizeof nq);
  for (int i = 0; i < total; i++) {
    const OtvItem *it = poolPtrs[i];
    char clean[256], nt[128];
    strip_card_year(it->title, clean, sizeof clean);
    norm_cmp(clean, nt, sizeof nt);
    int sc = 0;
    if (nq[0] && !strcmp(nt, nq)) sc = 1000;
    else if (nq[0] && strncmp(nt, nq, strlen(nq)) == 0) sc = 500;
    else if (ci_contains(clean, query) || ci_contains(it->rawTitle, query)) sc = 200;
    else if (ci_contains(it->category, query)) sc = 40;
    if (sc > 0) add_result_scored(it, sc);
  }
  sort_results();

  nextActorSearchAt = app_now() + 0.35;
}

void search_typed(const char *u) {
  if (!u || !*u) return;
  size_t cur = strlen(query);
  size_t add = strlen(u);
  if (cur + add < sizeof query) {
    strcat(query, u);
    run_search_now();
  }
}

static void search_enter(const void *params) {
  browser_preload_search_pool();
  phoneSeq = httpd_typed(0, NULL, 0);
  if (params && *(const char *)params) {
    snprintf(query, sizeof query, "%s", (const char *)params);
    inInput = 0;
    SDL_StopTextInput();
    hasActor = 0;
    actorMatched = 0;
    run_search_now();
    return;
  }
  /* Search memory: returning from Detail (Back) preserves query, results, focus, and scroll */
  if (query[0] && nresults > 0) {
    inInput = 0;
    SDL_StopTextInput();
    return;
  }
  query[0] = 0;
  inInput = 1;
  SDL_StartTextInput();
  hasActor = 0;
  actorMatched = 0;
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

static void ensure_visible(void) {
  int row = focusIdx / 4;
  float ch = 576.0f;
  float rowH = 616.0f;
  float base = hasActor ? 376.0f : 220.0f;
  float y = base + row * rowH;
  if (y + ch - targetScrollY > SB_H - 56.0f) {
    targetScrollY = y + ch - (SB_H - 56.0f);
  } else if (y - targetScrollY < 220.0f) {
    targetScrollY = y - 220.0f;
  }
  if (targetScrollY < 0.0f) targetScrollY = 0.0f;
}

static int search_key(int k) {
  if (k == K_DEL) {
    pop_utf8(query);
    run_search_now();
    return 1;
  }

  if (k == K_BACK) {
    if (inInput && SDL_IsTextInputActive()) {
      SDL_StopTextInput();
      if (nresults > 0) {
        inInput = 0;
        return 1;
      }
    }
    app_back();
    return 1;
  }

  if (inInput) {
    if (k == K_UP) {
      SDL_StopTextInput();
      topnav_focus(TAB_SEARCH);
      return 1;
    }
    if (k == K_DOWN) {
      SDL_StopTextInput();
      if (nresults > 0) {
        inInput = 0;
        focusIdx = 0;
        sound_focus();
      }
      return 1;
    }
    if (k == K_OK) {
      SDL_StopTextInput();
      if (nresults > 0) {
        inInput = 0;
        focusIdx = 0;
        sound_focus();
      } else {
        SDL_StartTextInput();
      }
      return 1;
    }
    return 1;
  }

  /* Grid navigation */
  if (k == K_UP) {
    if (focusIdx < 4) {
      inInput = 1;
      SDL_StartTextInput();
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
  if (k == K_LEFT && focusIdx % 4 > 0) { focusIdx--; sound_focus(); return 1; }
  if (k == K_RIGHT && focusIdx % 4 < 3 && focusIdx + 1 < nresults) { focusIdx++; sound_focus(); return 1; }
  if (k == K_OK && nresults > 0) {
    const OtvItem *it = results[focusIdx];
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
  float resY = 220.0f;

  /* TMDB Actor Spotlight Banner (scrolls cleanly with results) */
  if (hasActor) {
    float ax = 72.0f, ay = resY - scrollY, aw = SB_W - 144.0f, ah = 132.0f;
    if (ay + ah > 190.0f && ay < SB_H) {
      glass_draw(ax, ay, aw, ah, 20.0f, 1.0f, 0, 0, NULL);
      if (topActor.profileUrl[0]) {
        float asp = 0.0f;
        GLuint atex = img_get(topActor.profileUrl, 120, 120, &asp);
        if (atex) gfx_image(atex, ax + 18.0f, ay + 16.0f, 100.0f, 100.0f, 50.0f, 0xffffffffu, 0, 0, 1, 1);
      }
      char actorHdr[192];
      if (actorMatched > 0) snprintf(actorHdr, sizeof actorHdr, "%s  (%d films in catalog)", topActor.name, actorMatched);
      else snprintf(actorHdr, sizeof actorHdr, "%s", topActor.name);
      text_draw(actorHdr, ax + 140.0f, ay + 24.0f, 30, 700, RGB(255, 255, 255), 0, aw - 180.0f, ALIGN_LEFT);
      if (topActor.knownFor[0]) {
        char kf[300];
        snprintf(kf, sizeof kf, "Known for: %s", topActor.knownFor);
        text_draw(kf, ax + 140.0f, ay + 70.0f, 20, 500, ACC, 0, aw - 180.0f, ALIGN_LEFT);
      }
    }
    resY += 156.0f;
  }

  if (nresults == 0 && strlen(query) >= 2) {
    text_draw("Searching catalog...", SB_W * 0.5f, resY + 80.0f, 22, 500, RGBA(148, 163, 184, 220), 0, 1200.0f, ALIGN_CENTER);
  } else {
    /* 4-Column Borderless Stremio-style Results Grid */
    float cw = 340.0f, ch = 576.0f, rowH = 616.0f, gap = 52.0f, x0 = 204.0f;
    for (int i = 0; i < nresults; i++) {
      int row = i / 4;
      int col = i % 4;
      float x = x0 + col * (cw + gap);
      float y = resY + row * rowH - scrollY;
      if (y + ch < 190.0f || y > SB_H + 30.0f) continue;

      const OtvItem *it = results[i];
      int foc = (!inInput && !topNav.active && focusIdx == i);
      float imgH = 490.0f;
      if (foc) gfx_scale_push(1.05f, 1.05f, x + cw * 0.5f, y + imgH * 0.5f);
      gfx_rrect(x, y, cw, imgH, 16.0f, RGB(20, 26, 40));
      if (it->logo[0]) {
        float asp = 0.0f;
        GLuint tex = img_get(it->logo, 340, 490, &asp);
        if (tex) {
          float dw = cw, dh = imgH;
          if (asp > 0.01f) {
            if (cw / imgH > asp) { dh = imgH; dw = imgH * asp; }
            else { dw = cw; dh = cw / asp; }
          }
          gfx_image(tex, x + (cw - dw) * 0.5f, y + (imgH - dh) * 0.5f, dw, dh, 16.0f, 0xffffffffu, 0, 0, 1, 1);
        }
      }
      if (foc) gfx_ring_out(x, y, cw, imgH, 16.0f, 4.0f, ACC);
      char disp[256];
      strip_card_year(it->title, disp, sizeof disp);
      text_draw_wrapped(disp, x + cw * 0.5f, y + imgH + 16.0f, cw - 8.0f, 2, 30, 700,
                        foc ? RGB(255, 255, 255) : RGB(226, 232, 240), 0, ALIGN_CENTER, 35.0f);
      if (foc) gfx_scale_pop();
    }
  }

  /* Mask scrolled content cleanly above Search Input Pill */
  gfx_rect(0, 0, SB_W, 206.0f, RGB(10, 14, 24));

  /* Search Input Pill */
  float sx = 72.0f, sy = 126.0f, sw = SB_W - 144.0f, sh = 68.0f;
  glass_draw(sx, sy, sw, sh, 20.0f, 1.0f, inInput && !topNav.active, 0, NULL);
  if (query[0]) {
    text_draw(query, sx + 30.0f, sy + 18.0f, 28, 700, RGB(255, 255, 255), 0, sw - 280.0f, ALIGN_LEFT);
  } else {
    text_draw("Press OK to open TV keyboard and search...", sx + 30.0f, sy + 18.0f, 26, 500, RGBA(148, 163, 184, 190), 0, sw - 280.0f, ALIGN_LEFT);
  }

  char cnt[48];
  snprintf(cnt, sizeof cnt, "%d results", nresults);
  text_draw(cnt, sx + sw - 28.0f, sy + 20.0f, 22, 600, ACC, 0, 0, ALIGN_RIGHT);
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
