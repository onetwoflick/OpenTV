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
static uint32_t curAccent = RGB(0, 229, 255); /* OpenTV Electric Cyan (#00E5FF) accent */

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

static const TopTab RAIL_ORDER[TAB_COUNT] = {
  TAB_FREE,
  TAB_LIVE,
  TAB_MOVIES,
  TAB_SERIES,
  TAB_SEARCH,
  TAB_SETTINGS
};

static const char *TAB_LABELS[TAB_COUNT] = {
  "Live",
  "Movies",
  "Series",
  "Free",
  "Search",
  "Settings"
};

static int rail_pos_of(int tabIdx) {
  for (int i = 0; i < TAB_COUNT; i++) {
    if ((int)RAIL_ORDER[i] == tabIdx) return i;
  }
  return 0;
}

static void draw_rail_icon(TopTab tab, float cx, float cy, uint32_t col) {
  switch (tab) {
    case TAB_FREE:
      /* Globe / Free Web */
      gfx_ring(cx - 12.0f, cy - 12.0f, 24.0f, 24.0f, 12.0f, 2.2f, col);
      gfx_ring(cx - 5.5f, cy - 12.0f, 11.0f, 24.0f, 5.5f, 1.8f, col);
      gfx_rrect(cx - 11.5f, cy - 1.0f, 23.0f, 2.0f, 1.0f, col);
      break;
    case TAB_LIVE:
      /* Broadcast TV monitor + live dot */
      gfx_ring(cx - 13.0f, cy - 9.5f, 26.0f, 18.0f, 4.0f, 2.2f, col);
      gfx_circle(cx, cy - 0.5f, 3.6f, col);
      gfx_rrect(cx - 7.0f, cy + 10.5f, 14.0f, 2.4f, 1.2f, col);
      break;
    case TAB_MOVIES:
      /* Cinema frame / film reel */
      gfx_ring(cx - 13.0f, cy - 10.5f, 26.0f, 21.0f, 4.5f, 2.2f, col);
      gfx_rrect(cx - 8.5f, cy - 10.0f, 2.2f, 20.0f, 1.0f, col);
      gfx_rrect(cx + 6.3f, cy - 10.0f, 2.2f, 20.0f, 1.0f, col);
      gfx_rrect(cx - 12.0f, cy - 1.1f, 24.0f, 2.2f, 1.0f, col);
      break;
    case TAB_SERIES:
      /* Stacked episodes / decks */
      gfx_ring(cx - 8.5f, cy - 12.0f, 21.0f, 15.0f, 4.0f, 1.8f, col_alpha(col, 0.72f));
      gfx_rrect(cx - 12.5f, cy - 5.5f, 21.0f, 16.0f, 4.0f, PAGE);
      gfx_ring(cx - 12.5f, cy - 5.5f, 21.0f, 16.0f, 4.0f, 2.2f, col);
      gfx_rrect(cx - 7.0f, cy + 1.0f, 10.0f, 2.2f, 1.1f, col);
      gfx_rrect(cx - 7.0f, cy + 5.2f, 6.5f, 2.2f, 1.1f, col);
      break;
    case TAB_SEARCH:
      /* Magnifying glass */
      gfx_ring(cx - 11.0f, cy - 11.0f, 18.0f, 18.0f, 9.0f, 2.4f, col);
      gfx_rrect(cx + 4.0f, cy + 4.0f, 4.0f, 4.0f, 2.0f, col);
      gfx_rrect(cx + 7.2f, cy + 7.2f, 4.0f, 4.0f, 2.0f, col);
      gfx_rrect(cx + 9.5f, cy + 9.5f, 3.6f, 3.6f, 1.8f, col);
      break;
    case TAB_SETTINGS:
      /* Sliders */
      gfx_rrect(cx - 12.0f, cy - 8.5f, 24.0f, 2.2f, 1.1f, col);
      gfx_circle(cx - 4.0f, cy - 7.4f, 3.6f, col);
      gfx_rrect(cx - 12.0f, cy - 1.1f, 24.0f, 2.2f, 1.1f, col);
      gfx_circle(cx + 5.0f, cy, 3.6f, col);
      gfx_rrect(cx - 12.0f, cy + 6.3f, 24.0f, 2.2f, 1.1f, col);
      gfx_circle(cx - 2.0f, cy + 7.4f, 3.6f, col);
      break;
    default:
      break;
  }
}

static void layout_topnav(void) {
  float y = 176.0f;
  float h = 64.0f;
  float gap = 14.0f;
  for (int pos = 0; pos < TAB_COUNT; pos++) {
    int i = (int)RAIL_ORDER[pos];
    if (i == TAB_SEARCH) y += 22.0f; /* subtle divider gap before utilities */
    topNav.chipX[i] = 10.0f;
    topNav.chipW[i] = NAV_RAIL_EXP_W - 20.0f;
    topNav.chipY[i] = y;
    topNav.chipH[i] = h;
    y += h + gap;
  }
  topNav.laidOut = 1;
}

void topnav_focus(int idx) {
  if (idx < 0) idx = (int)activeModeTab;
  if (idx >= TAB_COUNT) idx = TAB_COUNT - 1;
  topNav.idx = idx;
  topNav.active = 1;
  if (!topNav.laidOut) layout_topnav();
  tween_to(&topNav.px, topNav.chipY[idx], 0.16f, EASE_OUT);
  tween_to(&topNav.pw, topNav.chipH[idx], 0.16f, EASE_OUT);
  tween_to(&topNav.pill, 1.0f, 0.14f, EASE_OUT);
  tween_to(&topNav.expand, 1.0f, 0.18f, EASE_OUT);
  sound_focus();
}

void topnav_release(void) {
  topNav.active = 0;
  tween_to(&topNav.pill, 0.0f, 0.14f, EASE_OUT);
  tween_to(&topNav.expand, 0.0f, 0.18f, EASE_OUT);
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
  int pos = rail_pos_of(topNav.idx);
  if (k == K_UP) {
    if (pos > 0) topnav_focus((int)RAIL_ORDER[pos - 1]);
    return 1;
  }
  if (k == K_DOWN) {
    if (pos < TAB_COUNT - 1) topnav_focus((int)RAIL_ORDER[pos + 1]);
    return 1;
  }
  if (k == K_LEFT) {
    return 1;
  }
  if (k == K_RIGHT || k == K_BACK) {
    topnav_release();
    sound_focus();
    return 1;
  }
  if (k == K_OK) {
    topnav_select_mode((TopTab)topNav.idx);
    topnav_release();
    return 1;
  }
  return 0;
}

void topnav_tick(float dt) {
  if (!topNav.laidOut) layout_topnav();
  tween_tick(&topNav.px, dt);
  tween_tick(&topNav.pw, dt);
  tween_tick(&topNav.pill, dt);
  tween_tick(&topNav.expand, dt);
}

void topnav_draw(void) {
  if (!topNav.laidOut) layout_topnav();
  float e = clampf(topNav.expand.v, 0.0f, 1.0f);
  float railW = NAV_RAIL_W + (NAV_RAIL_EXP_W - NAV_RAIL_W) * e;
  float itemPad = 10.0f;
  float itemW = railW - itemPad * 2.0f;

  /* Soft obsidian scrim to the right when rail expands over content */
  if (e > 0.02f) {
    gfx_rrect_h(railW, 0.0f, 220.0f * e, SB_H, 0.0f,
                RGBA(6, 9, 15, (int)(175.0f * e)), RGBA(6, 9, 15, 0));
  }

  /* Rich Obsidian/Slate Left-Rail surface */
  gfx_rect(0.0f, 0.0f, railW, SB_H, RGBA(13, 17, 27, 246));
  gfx_rect(railW - 1.5f, 0.0f, 1.5f, SB_H, RGBA(148, 163, 184, 34 + (int)(36.0f * e)));

  /* Brand mark at top */
  float brandCx = 38.0f;
  gfx_ring(brandCx - 17.0f, 44.0f, 34.0f, 34.0f, 17.0f, 3.0f, ACC);
  gfx_circle(brandCx, 61.0f, 5.5f, ACC);
  if (e > 0.18f) {
    gfx_opacity_push(clampf((e - 0.18f) / 0.6f, 0.0f, 1.0f));
    text_draw("OpenTV", 70.0f, 42.0f, 28, 800, RGB(248, 250, 252), 0.0f, 0, ALIGN_LEFT);
    char verBadge[40];
    snprintf(verBadge, sizeof verBadge, "v%s", update_current_ver());
    text_draw(verBadge, 70.0f, 74.0f, 14, 700, ACC, 0.0f, 0, ALIGN_LEFT);
    gfx_opacity_pop();
  }

  /* Subtle divider between primary modes and utilities */
  float divY = topNav.chipY[TAB_SEARCH] - 12.0f;
  gfx_rect(18.0f, divY, railW - 36.0f, 1.0f, RGBA(148, 163, 184, 42));

  /* Synchronized active mode highlight */
  int effectiveTab = (SCR == SCR_SETTINGS) ? TAB_SETTINGS : (SCR == SCR_SEARCH) ? TAB_SEARCH : (int)activeModeTab;
  if (effectiveTab >= 0 && effectiveTab < TAB_COUNT) {
    float ay = topNav.chipY[effectiveTab];
    float ah = topNav.chipH[effectiveTab];
    gfx_rrect(itemPad, ay, itemW, ah, 16.0f, col_alpha(ACC, 0.16f));
    gfx_rrect(3.0f, ay + 14.0f, 4.0f, ah - 28.0f, 2.0f, ACC);
    if (e < 0.5f && !topNav.active) {
      gfx_ring(itemPad, ay, itemW, ah, 16.0f, 1.5f, col_alpha(ACC, 0.55f));
    }
  }

  /* Focused gliding electric-cyan pill when D-pad is in the rail */
  if (topNav.pill.v > 0.02f) {
    float py = topNav.px.v;
    float ph = topNav.pw.v;
    gfx_rrect(itemPad, py, itemW, ph, 16.0f, col_alpha(ACC, 0.94f * topNav.pill.v));
    if (topNav.active) {
      gfx_focus_ring(itemPad, py, itemW, ph, 16.0f, ACC);
    }
  }

  for (int pos = 0; pos < TAB_COUNT; pos++) {
    int i = (int)RAIL_ORDER[pos];
    float iy = topNav.chipY[i];
    float ih = topNav.chipH[i];
    float cy = iy + ih * 0.5f;
    int isFocused = topNav.active && topNav.idx == i;
    int isMode = (i == effectiveTab);
    uint32_t icol = isFocused ? ACC_FG : isMode ? ACC : RGBA(203, 213, 225, 220);
    draw_rail_icon((TopTab)i, 38.0f, cy, icol);

    if (e > 0.14f) {
      float ta = clampf((e - 0.14f) / 0.55f, 0.0f, 1.0f);
      uint32_t tcol = isFocused ? ACC_FG : isMode ? RGB(248, 250, 252) : RGBA(226, 232, 240, 225);
      gfx_opacity_push(ta);
      text_draw(TAB_LABELS[i], 70.0f, iy + 18.0f, 24, isFocused || isMode ? 700 : 600,
                tcol, 0.0f, railW - 84.0f, ALIGN_LEFT);
      gfx_opacity_pop();
    }
  }

  /* Compact clock pinned at bottom of rail */
  gfx_rect(18.0f, SB_H - 86.0f, railW - 36.0f, 1.0f, RGBA(148, 163, 184, 34));
  time_t t = time(NULL);
  struct tm *lt = localtime(&t);
  if (lt) {
    int hr = lt->tm_hour % 12; if (hr == 0) hr = 12;
    char clk[32];
    if (e > 0.45f) {
      snprintf(clk, sizeof clk, "%d:%02d %s", hr, lt->tm_min, lt->tm_hour >= 12 ? "PM" : "AM");
      text_draw(clk, railW * 0.5f, SB_H - 60.0f, 22, 700, RGBA(226, 232, 240, 235), 0.0f, 0, ALIGN_CENTER);
    } else {
      snprintf(clk, sizeof clk, "%d:%02d", hr, lt->tm_min);
      text_draw(clk, railW * 0.5f, SB_H - 58.0f, 16, 700, RGBA(203, 213, 225, 225), 0.0f, 0, ALIGN_CENTER);
    }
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
  tween_set(&topNav.px, topNav.chipY[topNav.idx]);
  tween_set(&topNav.pw, topNav.chipH[topNav.idx]);
  tween_set(&topNav.pill, 0.0f);
  tween_set(&topNav.expand, 0.0f);

  if (screens[SCR_HOME] && screens[SCR_HOME]->enter) {
    screens[SCR_HOME]->enter(NULL);
  }
}

static int okHoldActive = 0;
static int okHoldFired = 0;
static double okHoldAt = 0.0;
static Scr okHoldScr = SCR_HOME;

static int ok_hold_allowed(void) {
  return !player_is_open() && !topNav.active &&
         (SCR == SCR_HOME || SCR == SCR_LIVE || SCR == SCR_SEARCH);
}

void app_key(int k, int down, int repeat) {
#ifdef OTV_BETA
  extern int settings_update_press(int, int, int);
  if (SCR == SCR_SETTINGS && !player_is_open() && settings_update_press(k, down, repeat)) return;
#endif
  if (k == K_OK && ok_hold_allowed()) {
    if (down && !repeat) {
      okHoldActive = 1; okHoldFired = 0; okHoldAt = nowSec; okHoldScr = SCR; return;
    }
    if (!down) {
      int shouldClick = (okHoldActive && !okHoldFired && okHoldScr == SCR);
      okHoldActive = 0; okHoldFired = 0;
      if (shouldClick && screens[SCR] && screens[SCR]->key) screens[SCR]->key(K_OK);
      return;
    }
    return;
  }
  if (!down) {
    if (k == K_OK) { okHoldActive = 0; okHoldFired = 0; }
    return;
  }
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
  if (okHoldActive && !okHoldFired && nowSec - okHoldAt >= 0.50) {
    okHoldFired = 1;
    if (ok_hold_allowed() && okHoldScr == SCR && screens[SCR] && screens[SCR]->key) {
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
    float centerX = NAV_RAIL_W + (SB_W - NAV_RAIL_W) * 0.5f;
    float x = centerX - w * 0.5f;
    float y = SB_H - 110.0f;
    gfx_opacity_push(toastState.a.v);
    gfx_rrect(x, y, w, 58.0f, 29.0f, RGBA(13, 17, 27, 240));
    gfx_ring(x, y, w, 58.0f, 29.0f, 1.8f, ACC);
    text_draw(toastState.msg, centerX, y + 16.0f, 24, 600, WHITE_A(255), 0.0f, 0, ALIGN_CENTER);
    gfx_opacity_pop();
  }
}
