#ifndef OTV_APP_H
#define OTV_APP_H

#include <stdint.h>
#include "core/anim.h"
#include "ui/gfx.h"

typedef enum {
  SCR_HOME = 0,
  SCR_LIVE,
  SCR_DETAIL,
  SCR_SEARCH,
  SCR_SETTINGS,
  SCR_N
} Scr;

typedef enum {
  TAB_LIVE = 0,
  TAB_MOVIES = 1,
  TAB_SERIES = 2,
  TAB_FREE = 3,
  TAB_SEARCH = 4,
  TAB_SETTINGS = 5,
  TAB_COUNT = 6
} TopTab;

typedef struct {
  void (*enter)(const void *params);
  void (*leave)(void);
  int  (*key)(int k);
  void (*tick)(float dt);
  void (*draw)(void);
  void (*text)(const char *utf8);
} Screen;

extern Scr SCR;
extern Screen *screens[SCR_N];
extern TopTab activeModeTab;

void app_init(void);
void app_register(Scr s, Screen *sc);
void app_go(Scr s, const void *params, int noStack);
void app_back(void);
void app_key(int k, int down, int repeat);
void app_text(const char *utf8);
void app_tick(float dt);
void app_draw(void);
void app_draw_under(void);

float app_dt(void);
double app_now(void);
unsigned app_frame(void);
int app_rtl(void);

void toast(const char *msg, int ms, const char *badge);
uint32_t accent_color(void);
uint32_t acc_a(float a);
#define ACC accent_color()
#define ACC2 RGB(56, 189, 248)
#define ACC3 RGB(125, 211, 252)
#define ACC_D RGB(0, 184, 212)
#define ACC_FG RGB(6, 18, 28)
#define PAGE RGB(11, 14, 22)
#define NAV_RAIL_W 76.0f
#define NAV_RAIL_EXP_W 240.0f
#define NAV_CONTENT_X 96.0f

GLuint bg_glass_tex(float *alphaOut);
unsigned int app_ambient_glass_tex(void);
void bg_set_url(const char *url);
void app_activity(void);

/* Nudge helper */
typedef struct { Timer1 t; float dx, dy; } Nudge;
void nudge_start(Nudge *n, int k);
void nudge_tick(Nudge *n, float dt);
float nudge_x(const Nudge *n);
float nudge_y(const Nudge *n);

/* Top Bar / Collapsible Left-Rail Sidebar (keeps TopNav symbol compatibility) */
typedef struct {
  int idx;
  int active;
  Tween px, pw, pill, expand;
  int laidOut;
  float chipX[TAB_COUNT], chipW[TAB_COUNT];
  float chipY[TAB_COUNT], chipH[TAB_COUNT];
} TopNav;

extern TopNav topNav;
void topnav_focus(int idx);
void topnav_release(void);
void topnav_select_mode(TopTab tab);
void topnav_tick(float dt);
void topnav_draw(void);
int  topnav_key(int k);

#endif
