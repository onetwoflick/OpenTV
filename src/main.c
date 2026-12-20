#include <SDL2/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "platform/plat.h"
#include "core/app.h"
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
      if (ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP) {
        int k = plat_map_key(&ev.key);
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
    gfx_begin(player_is_live_transparent() ? RGBA(0, 0, 0, 0) : RGB(10, 14, 24));
    app_draw();
    gfx_end();
    if (player_is_open()) { img_release_unused(8); gfx_pool_clear(); }
    else img_release_unused(0);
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

  store_flush();
  SDL_GL_DeleteContext(ctx);
  SDL_DestroyWindow(win);
  SDL_Quit();
  return 0;
}
