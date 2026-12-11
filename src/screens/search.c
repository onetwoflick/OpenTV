#include "core/app.h"
#include "core/keys.h"
#include "core/httpd.h"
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
static int nresults = 0;
static int focusIdx = 0;
static float scrollY = 0.0f;
static float targetScrollY = 0.0f;

static TmdbActor topActor;
static int hasActor = 0;
static double nextActorSearchAt = 0;
static unsigned searchGen = 0;
static int phoneSeq = 0;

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

static void pop_utf8(char *buf) {
  size_t n = strlen(buf);
  if (n > 0) {
    n--;
    while (n > 0 && (buf[n] & 0xc0) == 0x80) n--;
    buf[n] = 0;
  }
}

static void on_actor_cb(const TmdbActor *actors, int n, void *ud) {
  if ((unsigned)(uintptr_t)ud != searchGen) return;
  if (actors && n > 0) {
    topActor = actors[0];
    hasActor = 1;
  } else {
    hasActor = 0;
  }
}

static void run_search_now(void) {
  nresults = 0;
  focusIdx = 0;
  scrollY = 0.0f;
  targetScrollY = 0.0f;

  if (strlen(query) < 2) {
    hasActor = 0;
    return;
  }

  int total = browser_search_pool(poolPtrs, MAX_POOL_PTRS);
  for (int i = 0; i < total && nresults < MAX_RESULTS; i++) {
    const OtvItem *it = poolPtrs[i];
    if (ci_contains(it->title, query) || ci_contains(it->rawTitle, query) || ci_contains(it->category, query)) {
      results[nresults++] = it;
    }
  }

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
  if (params && *(const char *)params) {
    snprintf(query, sizeof query, "%s", (const char *)params);
    inInput = 0;
    SDL_StopTextInput();
  } else {
    query[0] = 0;
    inInput = 1;
    SDL_StartTextInput();
  }
  hasActor = 0;
  phoneSeq = httpd_typed(0, NULL, 0);
  run_search_now();
}

static void search_leave(void) {
  SDL_StopTextInput();
}

static void search_text(const char *utf8) {
  search_typed(utf8);
}

static void ensure_visible(void) {
  int row = focusIdx / 4;
  float rowH = 330.0f;
  float base = hasActor ? 390.0f : 230.0f;
  float y = base + row * rowH;
  if (y - targetScrollY > SB_H - 360.0f) targetScrollY = y - (SB_H - 360.0f);
  if (y - targetScrollY < base) targetScrollY = y - base;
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
    if (!inInput && nresults > 0) {
      inInput = 1;
      SDL_StartTextInput();
      return 1;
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
      if (nresults > 0) {
        inInput = 0;
        SDL_StopTextInput();
        focusIdx = 0;
        sound_focus();
      }
      return 1;
    }
    if (k == K_OK) {
      if (SDL_IsTextInputActive() && nresults > 0) {
        inInput = 0;
        SDL_StopTextInput();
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

  float resY = 220.0f;

  /* TMDB Actor Spotlight Banner */
  if (hasActor) {
    float ax = 72.0f, ay = resY, aw = SB_W - 144.0f, ah = 132.0f;
    glass_draw(ax, ay, aw, ah, 20.0f, 1.0f, 0, 0, NULL);
    if (topActor.profileUrl[0]) {
      float asp = 0.0f;
      GLuint atex = img_get(topActor.profileUrl, 120, 120, &asp);
      if (atex) gfx_image(atex, ax + 18.0f, ay + 16.0f, 100.0f, 100.0f, 50.0f, 0xffffffffu, 0, 0, 1, 1);
    }
    text_draw(topActor.name, ax + 140.0f, ay + 24.0f, 30, 700, RGB(255, 255, 255), 0, 700.0f, ALIGN_LEFT);
    if (topActor.knownFor[0]) {
      char kf[300];
      snprintf(kf, sizeof kf, "Known for: %s", topActor.knownFor);
      text_draw(kf, ax + 140.0f, ay + 70.0f, 20, 500, ACC, 0, aw - 180.0f, ALIGN_LEFT);
    }
    resY += 156.0f;
  }

  if (nresults == 0 && strlen(query) >= 2) {
    text_draw("No matching items in loaded categories. Browse a category first to populate search.",
              SB_W * 0.5f, resY + 80.0f, 22, 500, RGBA(148, 163, 184, 220), 0, 1200.0f, ALIGN_CENTER);
    return;
  }

  /* 4-Column Results Grid */
  float cw = 415.0f, ch = 294.0f, rowH = 330.0f, gap = 36.0f, x0 = 72.0f;
  for (int i = 0; i < nresults; i++) {
    int row = i / 4;
    int col = i % 4;
    float x = x0 + col * (cw + gap);
    float y = resY + row * rowH - scrollY;
    if (y + ch < resY - 20.0f || y > SB_H + 30.0f) continue;

    const OtvItem *it = results[i];
    int foc = (!inInput && !topNav.active && focusIdx == i);
    if (foc) gfx_scale_push(1.04f, 1.04f, x + cw * 0.5f, y + ch * 0.5f);
    gfx_rrect(x, y, cw, ch, 18.0f, RGB(20, 25, 38));
    gfx_rrect(x + 10.0f, y + 10.0f, cw - 20.0f, 196.0f, 12.0f, RGB(12, 16, 26));
    if (it->logo[0]) {
      float asp = 0.0f;
      GLuint tex = img_get(it->logo, 280, 280, &asp);
      if (tex) {
        float bw = cw - 32.0f, bh = 180.0f, dw = bw, dh = bh;
        if (asp > 0.01f) {
          if (bw / bh > asp) { dh = bh; dw = bh * asp; }
          else { dw = bw; dh = bw / asp; }
        }
        gfx_image(tex, x + 16.0f + (bw - dw) * 0.5f, y + 18.0f + (bh - dh) * 0.5f, dw, dh, 8.0f, 0xffffffffu, 0, 0, 1, 1);
      }
    }
    text_draw(it->title, x + 18.0f, y + 218.0f, 21, 700, RGB(248, 250, 252), 0, cw - 36.0f, ALIGN_LEFT);
    text_draw(it->category, x + 18.0f, y + 250.0f, 16, 500, RGBA(148, 163, 184, 220), 0, cw - 36.0f, ALIGN_LEFT);
    if (foc) {
      gfx_ring_out(x, y, cw, ch, 18.0f, 3.5f, ACC);
      gfx_scale_pop();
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
