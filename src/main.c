#include <SDL2/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "platform/plat.h"
#include "platform/mem.h"
#include "core/app.h"
#include "core/stremio.h"
#include "core/keys.h"
#include "core/net.h"
#include "core/store.h"
#include "core/pace.h"
#include "core/video.h"
#include "core/tmdb.h"
#include "core/update.h"
#include "ui/gfx.h"
#include "ui/text.h"
#include "ui/img.h"
#include "ui/sound.h"
#include "screens/player.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

extern void home_register(void);
extern void browser_register(void);
extern void detail_register(void);
extern void search_register(void);
extern void settings_register(void);

/* Memory guard every 2 s: frees poster cache & texture pool before Android kills the app or freezes the TV */
static void mem_guard(void) {
  static Uint32 gAt;
  static int gLvl;
  Uint32 now = SDL_GetTicks();
  if (now - gAt < 2000) return;
  gAt = now;
  int rss = -1, swp = -1;
  plat_mem_self(&rss, &swp);
  int fr = plat_mem_free_mb();
  int tot = plat_mem_total_mb();
  int lvl = 0;
  if (tot > 0 && rss > 0) {
    if (rss > tot * 30 / 100) lvl = 1;
    if (rss > tot * 40 / 100) lvl = 2;
  }
  if (fr >= 0 && fr < 60 && lvl < 1) lvl = 1;
  if (fr >= 0 && fr < 35) lvl = 2;
  if (lvl >= 2) {
    img_release_unused(4);
    gfx_pool_clear();
  } else if (lvl == 1) {
    img_release_unused(img_budget_mb() / 2);
    gfx_pool_clear();
  }
  if (lvl != gLvl) {
    fprintf(stderr, "[mem] guard %d -> %d: app %d MB, TV free %d MB of %d\n", gLvl, lvl, rss, fr, tot);
    gLvl = lvl;
  }
}

int main(int argc, char **argv) {
  (void)argc; (void)argv;
  plat_pre_init("app.opentv.tv");

  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_EVENTS) != 0) {
    fprintf(stderr, "[init] SDL_Init failed: %s\n", SDL_GetError());
    return 1;
  }

  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
  SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);

  int w = 1920, h = 1080;
  Uint32 flags = SDL_WINDOW_OPENGL | SDL_WINDOW_FULLSCREEN;
  plat_window_size(&w, &h, &flags);

  SDL_Window *win = SDL_CreateWindow("OpenTV", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, w, h, flags);
  if (!win) return 1;
  plat_post_window(win);

  SDL_GLContext ctx = SDL_GL_CreateContext(win);
  if (!ctx) return 1;
  SDL_GL_SetSwapInterval(1);

  int dw = 0, dh = 0;
  SDL_GL_GetDrawableSize(win, &dw, &dh);

  char ca[1024];
  snprintf(ca, sizeof ca, "%s/cacert.pem", plat_asset_dir());

  store_init(plat_data_dir());
  net_init(ca);
  tmdb_init();
  update_init();
  update_check(0);
  gfx_init(dw, dh);
  text_init(plat_asset_dir(), dh > 0 ? (float)dh / 1080.0f : 1.0f);
  img_init(plat_data_dir());
  cache_prune_start(200);
  {
    int memMb = plat_mem_total_mb();
    if (memMb > 0 && memMb < 1500) gfx_low_memory();
    if (memMb > 0) img_set_budget_mb(memMb < 1200 ? 40 : memMb < 3000 ? 96 : 144);
    double kbms = gfx_upload_kb_ms();
    long bud = kbms > 0 ? (long)(kbms * 3 * 1024) : 0;
    if (bud) {
      if (bud < 192L * 1024) bud = 192L * 1024;
      if (bud > 3L * 1024 * 1024) bud = 3L * 1024 * 1024;
      img_set_upload_budget(bud);
    }
    fprintf(stderr, "[perf] ram %d MB -> img budget %d MB, upload %.0f KB/ms (%ld KB/frame)\n",
            memMb, img_budget_mb(), kbms, bud ? bud / 1024 : 320);
  }
  video_init("app.opentv.tv");

  home_register();
  browser_register();
  detail_register();
  search_register();
  settings_register();
  app_init();

  Uint32 lastMs = SDL_GetTicks();
  int running = 1;
  while (running) {
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
      if (ev.type == SDL_QUIT) { running = 0; break; }
      int lc = plat_lifecycle(&ev);
      if (lc == 1) gfx_still_reset();
      if (ev.type == SDL_APP_WILLENTERBACKGROUND) {
        player_checkpoint();
        store_writes_wait();
        store_flush();
      }
      if (ev.type == SDL_APP_DIDENTERFOREGROUND) {
        static Uint32 lastAddonSyncMs = 0;
        Uint32 nowSync = SDL_GetTicks();
        if (stremio_has_auth() && (lastAddonSyncMs == 0 || (Uint32)(nowSync - lastAddonSyncMs) >= 300000u)) {
          lastAddonSyncMs = nowSync;
          stremio_sync_addons(NULL, NULL);
        }
      }
      if (ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP) {
        int k = plat_map_key(&ev.key);
        /* Throttle held D-pad repeats so focus never runs away on fast scrolling */
        if (ev.type == SDL_KEYDOWN && ev.key.repeat &&
            (k == K_LEFT || k == K_RIGHT || k == K_UP || k == K_DOWN)) {
          static Uint32 lastRepAt;
          static unsigned lastRepFrame;
          Uint32 nowRep = SDL_GetTicks();
          Uint32 gap = (k == K_UP || k == K_DOWN) ? 112 : 80;
          if (nowRep - lastRepAt < gap || lastRepFrame == (unsigned)app_frame()) continue;
          lastRepAt = nowRep;
          lastRepFrame = (unsigned)app_frame();
        }
        /* Hardware / OSK Backspace & Delete fallback while typing */
        if (k == K_NONE && ev.type == SDL_KEYDOWN && SDL_IsTextInputActive() &&
            (ev.key.keysym.sym == SDLK_BACKSPACE || ev.key.keysym.sym == SDLK_DELETE ||
             ev.key.keysym.scancode == SDL_SCANCODE_BACKSPACE)) {
          app_text("\b");
          continue;
        }
        if (k != K_NONE) app_key(k, ev.type == SDL_KEYDOWN, ev.key.repeat);
      } else if (ev.type == SDL_TEXTINPUT) {
        app_text(ev.text.text);
      }
    }

    net_pump();
    img_pump();
    video_pump();
    plat_luna_pump();

    Uint32 nowMs = SDL_GetTicks();
    float dt = (nowMs - lastMs) / 1000.0f;
    lastMs = nowMs;

    text_frame_begin();
    img_frame();
    app_tick(dt);
    store_pump();
    gfx_begin(player_is_live_transparent() ? RGBA(0, 0, 0, 0) : RGB(10, 14, 24));
    app_draw();
    gfx_end();
    if (player_is_open()) { img_release_unused(8); gfx_pool_clear(); }
    else img_release_unused(0);
    mem_guard();
    SDL_GL_SwapWindow(win);
    if (player_is_idle()) SDL_Delay(45);
    if (app_frame() == 1) {
      char mk[1024];
      snprintf(mk, sizeof mk, "%s/starting", plat_data_dir());
      unlink(mk);
      snprintf(mk, sizeof mk, "%s/starting.java", plat_data_dir());
      unlink(mk);
    }
  }

  player_checkpoint();
  store_writes_wait();
  store_flush();
  SDL_GL_DeleteContext(ctx);
  SDL_DestroyWindow(win);
  SDL_Quit();
  return 0;
}
