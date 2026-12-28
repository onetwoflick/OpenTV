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

static const TopTab NAV_ORDER[TAB_COUNT] = {
  TAB_FREE,
  TAB_LIVE,
  TAB_MOVIES,
  TAB_SERIES,
  TAB_SEARCH,
  TAB_SETTINGS
};

static const char *TAB_LABELS[TAB_COUNT] = {
  "Live TV",
  "Movies",
  "Series",
  "Home",
  "Search",
  "Settings"
};

static int nav_pos_of(int tabIdx) {
  for (int i = 0; i < TAB_COUNT; i++) {
    if ((int)NAV_ORDER[i] == tabIdx) return i;
  }
  return 0;
}

static void draw_nav_icon(TopTab tab, float cx, float cy, uint32_t col) {
  switch (tab) {
    case TAB_FREE:
      /* Home / Discover mark */
      gfx_ring(cx - 9.0f, cy - 9.0f, 18.0f, 18.0f, 9.0f, 2.0f, col);
      gfx_circle(cx, cy, 3.0f, col);
      break;
    case TAB_LIVE:
      /* Broadcast TV monitor + live dot */
      gfx_ring(cx - 10.0f, cy - 7.5f, 20.0f, 14.0f, 3.2f, 2.0f, col);
      gfx_circle(cx, cy - 0.5f, 2.8f, col);
      gfx_rrect(cx - 5.5f, cy + 8.0f, 11.0f, 2.0f, 1.0f, col);
      break;
    case TAB_MOVIES:
      /* Cinema frame */
      gfx_ring(cx - 10.0f, cy - 8.0f, 20.0f, 16.0f, 3.6f, 2.0f, col);
      gfx_rrect(cx - 6.5f, cy - 7.5f, 1.8f, 15.0f, 0.9f, col);
      gfx_rrect(cx + 4.7f, cy - 7.5f, 1.8f, 15.0f, 0.9f, col);
      gfx_rrect(cx - 9.2f, cy - 0.9f, 18.4f, 1.8f, 0.9f, col);
      break;
    case TAB_SERIES:
      /* Stacked episodes */
      gfx_ring(cx - 6.5f, cy - 9.0f, 16.0f, 11.5f, 3.0f, 1.6f, col_alpha(col, 0.72f));
      gfx_rrect(cx - 9.5f, cy - 4.0f, 16.0f, 12.5f, 3.0f, PAGE);
      gfx_ring(cx - 9.5f, cy - 4.0f, 16.0f, 12.5f, 3.0f, 1.9f, col);
      gfx_rrect(cx - 5.5f, cy + 1.0f, 8.0f, 1.8f, 0.9f, col);
      break;
    case TAB_SEARCH:
      /* Magnifying glass */
      gfx_ring(cx - 8.5f, cy - 8.5f, 14.0f, 14.0f, 7.0f, 2.1f, col);
      gfx_rrect(cx + 3.2f, cy + 3.2f, 3.2f, 3.2f, 1.6f, col);
      gfx_rrect(cx + 5.8f, cy + 5.8f, 3.0f, 3.0f, 1.5f, col);
      break;
    case TAB_SETTINGS:
      /* Sliders */
      gfx_rrect(cx - 9.5f, cy - 6.5f, 19.0f, 2.0f, 1.0f, col);
      gfx_circle(cx - 3.0f, cy - 5.5f, 2.8f, col);
      gfx_rrect(cx - 9.5f, cy - 1.0f, 19.0f, 2.0f, 1.0f, col);
      gfx_circle(cx + 4.0f, cy, 2.8f, col);
      gfx_rrect(cx - 9.5f, cy + 4.5f, 19.0f, 2.0f, 1.0f, col);
      gfx_circle(cx - 1.5f, cy + 5.5f, 2.8f, col);
      break;
    default:
      break;
  }
}

static void layout_topnav(void) {
  float h = 48.0f;
  float y = (NAV_BAR_H - h) * 0.5f;
  float gap = 12.0f;
  float totalW = 0.0f;
  float widths[TAB_COUNT];
  for (int pos = 0; pos < TAB_COUNT; pos++) {
    int i = (int)NAV_ORDER[pos];
    float tw = text_width(TAB_LABELS[i], 21, 700, 0);
    widths[pos] = tw + 68.0f; /* icon + comfortable horizontal padding */
    totalW += widths[pos];
  }
  totalW += gap * (TAB_COUNT - 1);

  float x = (SB_W - totalW) * 0.5f;
  for (int pos = 0; pos < TAB_COUNT; pos++) {
    int i = (int)NAV_ORDER[pos];
    topNav.chipX[i] = x;
    topNav.chipW[i] = widths[pos];
    topNav.chipY[i] = y;
    topNav.chipH[i] = h;
    x += widths[pos] + gap;
  }
  topNav.laidOut = 1;
}

void topnav_focus(int idx) {
  if (idx < 0) idx = (int)activeModeTab;
  if (idx >= TAB_COUNT) idx = TAB_COUNT - 1;
  topNav.idx = idx;
  topNav.active = 1;
  if (!topNav.laidOut) layout_topnav();
  tween_to(&topNav.px, topNav.chipX[idx], 0.16f, EASE_OUT);
  tween_to(&topNav.pw, topNav.chipW[idx], 0.16f, EASE_OUT);
  tween_to(&topNav.pill, 1.0f, 0.14f, EASE_OUT);
  tween_to(&topNav.expand, 0.0f, 0.14f, EASE_OUT);
  sound_focus();
}

void topnav_release(void) {
  topNav.active = 0;
  tween_to(&topNav.pill, 0.0f, 0.14f, EASE_OUT);
  tween_to(&topNav.expand, 0.0f, 0.14f, EASE_OUT);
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
  int pos = nav_pos_of(topNav.idx);
  if (k == K_LEFT) {
    if (pos > 0) topnav_focus((int)NAV_ORDER[pos - 1]);
    return 1;
  }
  if (k == K_RIGHT) {
    if (pos < TAB_COUNT - 1) topnav_focus((int)NAV_ORDER[pos + 1]);
    return 1;
  }
  if (k == K_UP) {
    return 1;
  }
  if (k == K_DOWN || k == K_BACK) {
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

  /* Obsidian dark-glass horizontal top bar */
  gfx_rect(0.0f, 0.0f, SB_W, NAV_BAR_H, RGBA(11, 14, 22, 244));
  gfx_rect(0.0f, NAV_BAR_H - 1.5f, SB_W, 1.5f, RGBA(148, 163, 184, 38));

  /* Left brand mark + title */
  float brandX = 56.0f;
  float cy = NAV_BAR_H * 0.5f;
  gfx_ring(brandX, cy - 15.0f, 30.0f, 30.0f, 15.0f, 2.8f, ACC);
  gfx_circle(brandX + 15.0f, cy, 4.8f, ACC);
  text_draw("OpenTV", brandX + 42.0f, cy - 15.0f, 26, 800, RGB(248, 250, 252), 0.0f, 0, ALIGN_LEFT);

  /* Subtle pill track behind centered navigation tabs */
  float trackX = topNav.chipX[NAV_ORDER[0]] - 8.0f;
  float trackEnd = topNav.chipX[NAV_ORDER[TAB_COUNT - 1]] + topNav.chipW[NAV_ORDER[TAB_COUNT - 1]] + 8.0f;
  float trackY = 10.0f;
  float trackH = NAV_BAR_H - 20.0f;
  gfx_rrect(trackX, trackY, trackEnd - trackX, trackH, 30.0f, RGBA(18, 24, 38, 215));
  gfx_ring(trackX, trackY, trackEnd - trackX, trackH, 30.0f, 1.0f, RGBA(148, 163, 184, 38));

  /* Active mode pill indicator */
  int effectiveTab = (SCR == SCR_SETTINGS) ? TAB_SETTINGS : (SCR == SCR_SEARCH) ? TAB_SEARCH : (int)activeModeTab;
  if (effectiveTab >= 0 && effectiveTab < TAB_COUNT) {
    float ax = topNav.chipX[effectiveTab];
    float aw = topNav.chipW[effectiveTab];
    float ay = topNav.chipY[effectiveTab];
    float ah = topNav.chipH[effectiveTab];
    gfx_rrect(ax, ay, aw, ah, 24.0f, col_alpha(ACC, 0.16f));
    gfx_rrect(ax + 18.0f, ay + ah - 3.5f, aw - 36.0f, 3.0f, 1.5f, ACC);
    if (!topNav.active) {
      gfx_ring(ax, ay, aw, ah, 24.0f, 1.2f, col_alpha(ACC, 0.50f));
    }
  }

  /* Gliding electric-cyan focus pill when D-pad is in the top bar */
  if (topNav.pill.v > 0.02f) {
    float px = topNav.px.v;
    float pw = topNav.pw.v;
    float py = topNav.chipY[0];
    float ph = topNav.chipH[0];
    gfx_rrect(px, py, pw, ph, 24.0f, col_alpha(ACC, 0.96f * topNav.pill.v));
    if (topNav.active) {
      gfx_focus_ring(px, py, pw, ph, 24.0f, ACC);
    }
  }

  for (int pos = 0; pos < TAB_COUNT; pos++) {
    int i = (int)NAV_ORDER[pos];
    float ix = topNav.chipX[i];
    float iy = topNav.chipY[i];
    float ih = topNav.chipH[i];
    float icy = iy + ih * 0.5f;
    int isFocused = topNav.active && topNav.idx == i;
    int isMode = (i == effectiveTab);
    uint32_t icol = isFocused ? ACC_FG : isMode ? ACC : RGBA(203, 213, 225, 215);
    uint32_t tcol = isFocused ? ACC_FG : isMode ? RGB(248, 250, 252) : RGBA(226, 232, 240, 225);
    draw_nav_icon((TopTab)i, ix + 24.0f, icy, icol);
    text_draw(TAB_LABELS[i], ix + 44.0f, iy + 11.0f, 21, isFocused || isMode ? 800 : 600,
              tcol, 0.0f, 0, ALIGN_LEFT);
  }

  /* Right-aligned compact clock */
  time_t t = time(NULL);
  struct tm *lt = localtime(&t);
  if (lt) {
    int hr = lt->tm_hour % 12; if (hr == 0) hr = 12;
    char clk[32];
    snprintf(clk, sizeof clk, "%d:%02d %s", hr, lt->tm_min, lt->tm_hour >= 12 ? "PM" : "AM");
    text_draw(clk, SB_W - 56.0f, cy - 12.0f, 21, 700, RGBA(226, 232, 240, 230), 0.0f, 0, ALIGN_RIGHT);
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
    float centerX = SB_W * 0.5f;
    float x = centerX - w * 0.5f;
    float y = SB_H - 110.0f;
    gfx_opacity_push(toastState.a.v);
    gfx_rrect(x, y, w, 58.0f, 29.0f, RGBA(13, 17, 27, 240));
    gfx_ring(x, y, w, 58.0f, 29.0f, 1.8f, ACC);
    text_draw(toastState.msg, centerX, y + 16.0f, 24, 600, WHITE_A(255), 0.0f, 0, ALIGN_CENTER);
    gfx_opacity_pop();
  }
}
