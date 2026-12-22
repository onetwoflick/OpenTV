#include "core/app.h"
#include "core/keys.h"
#include "core/store.h"
#include "core/i18n.h"
#include "core/update.h"
#include "screens/player.h"
#include "ui/gfx.h"
#include "ui/text.h"
#include "ui/glass.h"
#include "ui/sound.h"
#include "platform/plat.h"
#include <SDL2/SDL.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

Scr SCR = SCR_HOME;
Screen *screens[SCR_N];
TopTab activeModeTab = TAB_FREE;
TopNav topNav;

static double nowSec = 0;
static float lastDt = 0.016f;
static unsigned frameNum = 0;
static uint32_t curAccent = RGB(56, 189, 248); /* OpenTV Sky Blue accent */

static Scr backStack[8];
static int nback = 0;

static struct {
  char msg[256];
  char badge[32];
  double hideAt;
  Tween a;
} toastState;

void nudge_start(Nudge *n, int k) {
  if (!n) return;
  n->dx = (k == K_LEFT) ? -8.0f : (k == K_RIGHT) ? 8.0f : 0.0f;
  n->dy = (k == K_UP) ? -8.0f : (k == K_DOWN) ? 8.0f : 0.0f;
  timer_start(&n->t, 0.18f);
}

void nudge_tick(Nudge *n, float dt) {
  if (!n) return;
  timer_tick(&n->t, dt);
}

float nudge_x(const Nudge *n) {
  if (!n || !n->t.on) return 0.0f;
  float k = timer_x(&n->t);
  float s = (k < 0.5f) ? (k * 2.0f) : (1.0f - k) * 2.0f;
  return n->dx * s;
}

float nudge_y(const Nudge *n) {
  if (!n || !n->t.on) return 0.0f;
  float k = timer_x(&n->t);
  float s = (k < 0.5f) ? (k * 2.0f) : (1.0f - k) * 2.0f;
  return n->dy * s;
}

float app_dt(void) { return lastDt; }
double app_now(void) { return nowSec; }
unsigned app_frame(void) { return frameNum; }
int app_rtl(void) { return 0; }
uint32_t accent_color(void) { return curAccent; }
uint32_t acc_a(float a) { return col_alpha(curAccent | 0xff000000u, a); }
unsigned int app_ambient_glass_tex(void) { return 0; }
void app_activity(void) {}
float app_idle(void) { return 0.0f; }
int atvSafeStart = 0;

GLuint bg_glass_tex(float *alphaOut) {
  if (alphaOut) *alphaOut = 0.0f;
  return 0;
}

void bg_set_url(const char *url) { (void)url; }

void toast(const char *msg, int ms, const char *badge) {
  if (!msg || !*msg) return;
  snprintf(toastState.msg, sizeof toastState.msg, "%s", msg);
  snprintf(toastState.badge, sizeof toastState.badge, "%s", badge ? badge : "");
  toastState.hideAt = nowSec + (ms > 0 ? ms / 1000.0 : 2.5);
  tween_to(&toastState.a, 1.0f, 0.2f, EASE_OUT);
}

static const char *TAB_LABELS[TAB_COUNT] = {
  "Live TV",
  "Movies",
  "TV Series",
  "Free Web",
  "Search",
  "Settings"
};

static void layout_topnav(void) {
  float x = 316.0f;
  for (int i = 0; i < TAB_COUNT; i++) {
    float w = (i == TAB_SEARCH) ? 260.0f : (text_width(TAB_LABELS[i], 27, 700, 0) + 50.0f);
    topNav.chipX[i] = x;
    topNav.chipW[i] = w;
    x += w + 14.0f;
  }
  topNav.laidOut = 1;
}

void topnav_focus(int idx) {
  if (idx < 0) idx = (int)activeModeTab;
  if (idx >= TAB_COUNT) idx = TAB_COUNT - 1;
  topNav.idx = idx;
  topNav.active = 1;
  if (!topNav.laidOut) layout_topnav();
  tween_to(&topNav.px, topNav.chipX[idx], 0.18f, EASE_OUT);
  tween_to(&topNav.pw, topNav.chipW[idx], 0.18f, EASE_OUT);
  tween_to(&topNav.pill, 1.0f, 0.15f, EASE_OUT);
  sound_focus();
}

void topnav_release(void) {
  topNav.active = 0;
  tween_to(&topNav.pill, 0.0f, 0.15f, EASE_OUT);
}

void topnav_select_mode(TopTab tab) {
  if (tab >= TAB_LIVE && tab <= TAB_FREE) {
    activeModeTab = tab;
    if (SCR != SCR_HOME) app_go(SCR_HOME, NULL, 1);
    else if (screens[SCR_HOME] && screens[SCR_HOME]->enter) screens[SCR_HOME]->enter(NULL);
  } else if (tab == TAB_SEARCH) {
    app_go(SCR_SEARCH, NULL, 0);
  } else if (tab == TAB_SETTINGS) {
    app_go(SCR_SETTINGS, NULL, 0);
  }
  sound_play(SND_TAB);
}

int topnav_key(int k) {
  if (!topNav.active) return 0;
  if (k == K_LEFT) {
    if (topNav.idx > 0) topnav_focus(topNav.idx - 1);
    return 1;
  }
  if (k == K_RIGHT) {
    if (topNav.idx < TAB_COUNT - 1) topnav_focus(topNav.idx + 1);
    return 1;
  }
  if (k == K_OK) {
    topnav_select_mode((TopTab)topNav.idx);
    topnav_release();
    return 1;
  }
  if (k == K_DOWN) {
    topnav_release();
    sound_focus();
    return 1;
  }
  return 0;
}

void topnav_tick(float dt) {
  if (!topNav.laidOut) layout_topnav();
  tween_tick(&topNav.px, dt);
  tween_tick(&topNav.pw, dt);
  tween_tick(&topNav.pill, dt);
}

void topnav_draw(void) {
  if (!topNav.laidOut) layout_topnav();

  /* Vibrant Midnight Navy Top Bar */
  gfx_rrect(44.0f, 20.0f, SB_W - 88.0f, 88.0f, 24.0f, RGBA(17, 24, 39, 238));
  gfx_ring(44.0f, 20.0f, SB_W - 88.0f, 88.0f, 24.0f, 1.5f, RGBA(148, 163, 184, 60));

  /* Brand Title */
  text_draw("OpenTV", 78.0f, 44.0f, 36, 800, RGB(255, 255, 255), 0.0f, 0, ALIGN_LEFT);
  char verBadge[40];
  snprintf(verBadge, sizeof verBadge, "v%s", update_current_ver());
  text_draw(verBadge, 218.0f, 54.0f, 19, 700, ACC, 0.0f, 0, ALIGN_LEFT);

  /* Recessed Search Box background */
  float sbx = topNav.chipX[TAB_SEARCH];
  float sbw = topNav.chipW[TAB_SEARCH];
  gfx_rrect(sbx, 33.0f, sbw, 62.0f, 20.0f, RGBA(9, 13, 24, 235));
  gfx_ring(sbx, 33.0f, sbw, 62.0f, 20.0f, 1.5f, RGBA(148, 163, 184, 80));

  /* Active mode pill (synchronized single source of truth!) */
  int effectiveTab = (SCR == SCR_SETTINGS) ? TAB_SETTINGS : (SCR == SCR_SEARCH) ? TAB_SEARCH : (int)activeModeTab;
  if (effectiveTab >= 0 && effectiveTab < TAB_COUNT) {
    float ax = topNav.chipX[effectiveTab];
    float aw = topNav.chipW[effectiveTab];
    gfx_rrect(ax, 33.0f, aw, 62.0f, 20.0f, RGBA(56, 189, 248, 86));
    gfx_ring(ax, 33.0f, aw, 62.0f, 20.0f, 2.5f, RGB(56, 189, 248));
  }

  /* Focused gliding pill when D-pad is in TopNav */
  if (topNav.pill.v > 0.01f) {
    gfx_rrect(topNav.px.v, 33.0f, topNav.pw.v, 62.0f, 20.0f, col_alpha(ACC, 0.96f * topNav.pill.v));
  }

  for (int i = 0; i < TAB_COUNT; i++) {
    int isFocused = topNav.active && topNav.idx == i;
    int isMode = (i == (int)activeModeTab);
    uint32_t col = isFocused ? RGB(10, 14, 24) : isMode ? RGB(255, 255, 255) : RGBA(226, 232, 240, 235);
    if (i == TAB_SEARCH) {
      float ix = topNav.chipX[i] + 22.0f;
      float iy = 51.0f;
      uint32_t icol = isFocused ? RGB(10, 14, 24) : ACC;
      gfx_ring(ix, iy, 18.0f, 18.0f, 9.0f, 2.5f, icol);
      gfx_rrect(ix + 14.0f, iy + 14.0f, 8.0f, 3.0f, 1.5f, icol);
      text_draw("Search...", topNav.chipX[i] + 54.0f, 47.0f, 25, isFocused ? 700 : 600,
                isFocused ? RGB(10, 14, 24) : RGBA(203, 213, 225, 230), 0.0f, 0, ALIGN_LEFT);
    } else {
      float cx = topNav.chipX[i] + topNav.chipW[i] * 0.5f;
      text_draw(TAB_LABELS[i], cx, 46.0f, 27, isFocused || isMode ? 700 : 600, col, 0.0f, 0, ALIGN_CENTER);
    }
  }

  /* Live Clock on right */
  time_t t = time(NULL);
  struct tm *lt = localtime(&t);
  if (lt) {
    char clk[32];
    int hr = lt->tm_hour % 12; if (hr == 0) hr = 12;
    snprintf(clk, sizeof clk, "%d:%02d %s", hr, lt->tm_min, lt->tm_hour >= 12 ? "PM" : "AM");
    text_draw(clk, SB_W - 78.0f, 47.0f, 26, 700, RGB(241, 245, 249), 0.0f, 0, ALIGN_RIGHT);
  }
}

void app_register(Scr s, Screen *sc) {
  if (s >= 0 && s < SCR_N) screens[s] = sc;
}

void app_go(Scr s, const void *params, int noStack) {
  if (s < 0 || s >= SCR_N) return;
  if (!noStack && SCR != s && nback < 8) {
    backStack[nback++] = SCR;
  }
  if (screens[SCR] && screens[SCR]->leave) screens[SCR]->leave();
  SCR = s;
  if (screens[SCR] && screens[SCR]->enter) screens[SCR]->enter(params);
}

void app_back(void) {
  static double lastBackAt = -10.0;
  if (nback > 0) {
    Scr prev = backStack[--nback];
    if (screens[SCR] && screens[SCR]->leave) screens[SCR]->leave();
    SCR = prev;
    if (screens[SCR] && screens[SCR]->enter) screens[SCR]->enter(NULL);
    return;
  }
  if (SCR == SCR_HOME) {
    if (nowSec - lastBackAt <= 2.2) {
      SDL_Event q;
      memset(&q, 0, sizeof q);
      q.type = SDL_QUIT;
      SDL_PushEvent(&q);
    } else {
      lastBackAt = nowSec;
      toast("Press Back again to exit", 2000, NULL);
    }
  }
}

void app_init(void) {
  /* Single source of truth for startup tab: Live TV if IPTV configured, else Free Web */
  const char *srv = store_get("xtream_url", "");
  const char *usr = store_get("xtream_user", "");
  activeModeTab = (srv && *srv && usr && *usr) ? TAB_LIVE : TAB_FREE;

  topNav.idx = (int)activeModeTab;
  topNav.active = 0;
  layout_topnav();
  tween_set(&topNav.px, topNav.chipX[topNav.idx]);
  tween_set(&topNav.pw, topNav.chipW[topNav.idx]);
  tween_set(&topNav.pill, 0.0f);

  if (screens[SCR_HOME] && screens[SCR_HOME]->enter) {
    screens[SCR_HOME]->enter(NULL);
  }
}

static int okHoldActive = 0;
static int okHoldFired = 0;
static double okHoldAt = 0.0;

void app_key(int k, int down, int repeat) {
#ifdef OTV_BETA
  extern int settings_update_press(int, int, int);
  if (SCR == SCR_SETTINGS && !player_is_open() && settings_update_press(k, down, repeat)) return;
#endif
  if (k == K_OK && SCR == SCR_HOME && !player_is_open() && !topNav.active) {
    if (down && !repeat) {
      okHoldActive = 1; okHoldFired = 0; okHoldAt = nowSec; return;
    }
    if (!down) {
      int shouldClick = (okHoldActive && !okHoldFired);
      okHoldActive = 0; okHoldFired = 0;
      if (shouldClick && screens[SCR] && screens[SCR]->key) screens[SCR]->key(K_OK);
      return;
    }
    return;
  }
  if (!down) return;
  if (repeat && k == K_OK && (SCR == SCR_SETTINGS || SCR == SCR_SEARCH)) return;
  if (player_is_open() && player_key(k)) return;
  if (topnav_key(k)) return;
  if (screens[SCR] && screens[SCR]->key && screens[SCR]->key(k)) return;
  if (k == K_BACK) app_back();
}

void app_text(const char *utf8) {
  if (player_is_open()) { player_text(utf8); return; }
  if (screens[SCR] && screens[SCR]->text) screens[SCR]->text(utf8);
}

void app_tick(float dt) {
  lastDt = dt > 0.001f && dt < 0.1f ? dt : 0.016f;
  nowSec += lastDt;
  frameNum++;
  if (okHoldActive && !okHoldFired && nowSec - okHoldAt >= 0.55) {
    okHoldFired = 1;
    if (SCR == SCR_HOME && !player_is_open() && !topNav.active && screens[SCR] && screens[SCR]->key) {
      screens[SCR]->key(K_LONG_OK);
    }
  }
  topnav_tick(lastDt);
  tween_tick(&toastState.a, lastDt);
  if (toastState.a.v > 0.01f && nowSec >= toastState.hideAt) {
    tween_to(&toastState.a, 0.0f, 0.25f, EASE_OUT);
  }
  if (player_is_open()) player_tick(lastDt);
  else if (screens[SCR] && screens[SCR]->tick) screens[SCR]->tick(lastDt);
}

void app_draw_under(void) {
  if (player_is_open()) {
    player_draw();
    return;
  }
  if (screens[SCR] && screens[SCR]->draw) screens[SCR]->draw();
  topnav_draw();
}

void app_draw(void) {
  app_draw_under();
  if (toastState.a.v > 0.01f) {
    float w = text_width(toastState.msg, 24, 600, 0) + 64.0f;
    float x = (SB_W - w) * 0.5f;
    float y = SB_H - 110.0f;
    gfx_opacity_push(toastState.a.v);
    gfx_rrect(x, y, w, 58.0f, 29.0f, RGBA(15, 23, 42, 235));
    gfx_ring(x, y, w, 58.0f, 29.0f, 1.5f, ACC);
    text_draw(toastState.msg, SB_W * 0.5f, y + 16.0f, 24, 600, WHITE_A(255), 0.0f, 0, ALIGN_CENTER);
    gfx_opacity_pop();
  }
}
