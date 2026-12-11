#include "core/app.h"
#include "core/keys.h"
#include "core/store.h"
#include "core/update.h"
#include "core/xtream.h"
#include "core/httpd.h"
#include "ui/gfx.h"
#include "ui/glass.h"
#include "ui/qr.h"
#include "ui/text.h"
#include "ui/sound.h"
#include <SDL2/SDL.h>
#include <stdio.h>
#include <string.h>

static OtvConfig cfg;
static int editingField = -1; /* 0=url, 1=user, 2=pass */
static int colIdx = 0;        /* 0=IPTV Account, 1=App & Updates */
static int rowLeft = 0;       /* 0=url, 1=user, 2=pass, 3=Connect, 4=Disconnect */
static int rowRight = 0;      /* 0=Default Player, 1=Update Channel, 2=Check/Install Update */

static int connecting = 0;
static int phoneSeq = 0;
static char statusMsg[256];
static char qrUrl[512];

static void pop_utf8(char *buf) {
  size_t n = strlen(buf);
  if (n > 0) {
    n--;
    while (n > 0 && (buf[n] & 0xc0) == 0x80) n--;
    buf[n] = 0;
  }
}

static void on_auth_done(int ok, const char *err, const OtvConfig *prof, void *ud) {
  (void)ud;
  connecting = 0;
  if (ok && prof) {
    cfg = *prof;
    xtream_save_config(&cfg);
    snprintf(statusMsg, sizeof statusMsg, "Connected: %s (Expires %s)", cfg.status, cfg.expiry);
    toast("IPTV Connected!", 2500, "IPTV");
  } else {
    snprintf(statusMsg, sizeof statusMsg, "%s", (err && *err) ? err : "Connection failed");
    toast(statusMsg, 3000, "ERROR");
  }
}

static void settings_enter(const void *p) {
  (void)p;
  xtream_load_config(&cfg);
  editingField = -1;
  SDL_StopTextInput();
  connecting = 0;
  statusMsg[0] = 0;
  if (cfg.configured) {
    snprintf(statusMsg, sizeof statusMsg, "Connected (%s)", cfg.expiry[0] ? cfg.expiry : "Active");
  }
  httpd_start();
  if (!httpd_url("", qrUrl, sizeof qrUrl)) qrUrl[0] = 0;
  phoneSeq = httpd_typed(0, NULL, 0);
}

static void settings_leave(void) {
  editingField = -1;
  SDL_StopTextInput();
}

static char *active_field_buf(size_t *cap) {
  if (editingField == 0) { *cap = sizeof cfg.serverUrl; return cfg.serverUrl; }
  if (editingField == 1) { *cap = sizeof cfg.username; return cfg.username; }
  if (editingField == 2) { *cap = sizeof cfg.password; return cfg.password; }
  *cap = 0;
  return NULL;
}

static void settings_text(const char *utf8) {
  if (editingField < 0 || !utf8) return;
  size_t cap = 0;
  char *buf = active_field_buf(&cap);
  if (buf && strlen(buf) + strlen(utf8) < cap) strcat(buf, utf8);
}

static int settings_key(int k) {
  if (editingField >= 0) {
    if (k == K_DEL) {
      size_t cap = 0;
      char *buf = active_field_buf(&cap);
      if (buf) pop_utf8(buf);
      return 1;
    }
    if (k == K_BACK || k == K_OK) {
      editingField = -1;
      SDL_StopTextInput();
      return 1;
    }
    if (k == K_DOWN || k == K_UP) {
      editingField = -1;
      SDL_StopTextInput();
      /* fall through to move row */
    } else {
      return 1;
    }
  }

  if (k == K_BACK) {
    app_back();
    return 1;
  }

  if (k == K_LEFT) { colIdx = 0; sound_focus(); return 1; }
  if (k == K_RIGHT) { colIdx = 1; sound_focus(); return 1; }

  if (k == K_UP) {
    if (colIdx == 0 && rowLeft > 0) { rowLeft--; sound_focus(); return 1; }
    if (colIdx == 1 && rowRight > 0) { rowRight--; sound_focus(); return 1; }
    topnav_focus(TAB_SETTINGS);
    return 1;
  }
  if (k == K_DOWN) {
    if (colIdx == 0 && rowLeft < 4) { rowLeft++; sound_focus(); return 1; }
    if (colIdx == 1 && rowRight < 2) { rowRight++; sound_focus(); return 1; }
    return 1;
  }

  if (k == K_OK) {
    if (colIdx == 0) {
      if (rowLeft <= 2) {
        editingField = rowLeft;
        SDL_StartTextInput();
      } else if (rowLeft == 3 && !connecting) {
        connecting = 1;
        snprintf(statusMsg, sizeof statusMsg, "Authenticating...");
        xtream_authenticate(&cfg, on_auth_done, NULL);
      } else if (rowLeft == 4) {
        xtream_clear_config();
        memset(&cfg, 0, sizeof cfg);
        snprintf(statusMsg, sizeof statusMsg, "Disconnected");
        toast("IPTV Disconnected", 2200, "IPTV");
      }
    } else {
      if (rowRight == 0) {
        const char *cur = store_get("default_player", "exo");
        store_set("default_player", strcmp(cur, "vlc") == 0 ? "exo" : "vlc");
        sound_play(SND_TOGGLE);
      } else if (rowRight == 1) {
        const char *ch = update_channel();
        update_set_channel(strcmp(ch, "beta") == 0 ? "stable" : "beta");
        sound_play(SND_TOGGLE);
      } else if (rowRight == 2) {
        if (update_state() == UPD_AVAIL) {
          update_start_install();
        } else {
          update_check(1);
        }
      }
    }
    return 1;
  }
  return 0;
}

static void settings_tick(float dt) {
  (void)dt;
  char pbuf[256];
  int nseq = httpd_typed(phoneSeq, pbuf, sizeof pbuf);
  if (nseq > phoneSeq) {
    phoneSeq = nseq;
    int target = (editingField >= 0) ? editingField : (colIdx == 0 && rowLeft <= 2) ? rowLeft : -1;
    if (target == 0) snprintf(cfg.serverUrl, sizeof cfg.serverUrl, "%s", pbuf);
    else if (target == 1) snprintf(cfg.username, sizeof cfg.username, "%s", pbuf);
    else if (target == 2) snprintf(cfg.password, sizeof cfg.password, "%s", pbuf);
    if (target >= 0) toast("Received from phone", 1800, "PHONE");
  }
}

static void draw_field(const char *label, const char *val, int mask, float x, float y, float w, int focused, int editing) {
  text_draw(label, x, y, 18, 600, editing ? ACC : RGBA(148, 163, 184, 220), 0, 0, ALIGN_LEFT);
  float by = y + 26.0f;
  gfx_rrect(x, by, w, 54.0f, 14.0f, editing ? RGB(15, 32, 54) : RGB(20, 26, 40));
  gfx_ring(x, by, w, 54.0f, 14.0f, (focused || editing) ? 2.5f : 1.0f, (focused || editing) ? ACC : RGBA(255, 255, 255, 38));
  char disp[128];
  if (mask && val && *val) {
    size_t len = strlen(val);
    if (len > 32) len = 32;
    memset(disp, '*', len);
    disp[len] = 0;
  } else {
    snprintf(disp, sizeof disp, "%s", (val && *val) ? val : "(press OK for TV keyboard)");
  }
  text_draw(disp, x + 18.0f, by + 14.0f, 20, 500, (val && *val) ? RGB(248, 250, 252) : RGBA(148, 163, 184, 150), 0, w - 36.0f, ALIGN_LEFT);
}

static void settings_draw(void) {
  text_draw("Settings", 72.0f, 128.0f, 38, 700, RGB(255, 255, 255), 0, 0, ALIGN_LEFT);

  /* Left Panel: IPTV Xtream Login */
  float lx = 72.0f, ly = 196.0f, lw = 840.0f, lh = 560.0f;
  glass_draw(lx, ly, lw, lh, 22.0f, 1.0f, 0, 0, NULL);
  text_draw("IPTV Xtream Account", lx + 32.0f, ly + 26.0f, 26, 700, ACC, 0, 0, ALIGN_LEFT);

  draw_field("Server URL (e.g. http://provider.com:8080)", cfg.serverUrl, 0, lx + 32.0f, ly + 74.0f, lw - 64.0f, !topNav.active && colIdx == 0 && rowLeft == 0, editingField == 0);
  draw_field("Username", cfg.username, 0, lx + 32.0f, ly + 170.0f, lw - 64.0f, !topNav.active && colIdx == 0 && rowLeft == 1, editingField == 1);
  draw_field("Password", cfg.password, 1, lx + 32.0f, ly + 266.0f, lw - 64.0f, !topNav.active && colIdx == 0 && rowLeft == 2, editingField == 2);

  /* Connect & Disconnect buttons */
  float by = ly + 372.0f;
  int focConn = (!topNav.active && colIdx == 0 && rowLeft == 3);
  int focDisc = (!topNav.active && colIdx == 0 && rowLeft == 4);
  gfx_rrect(lx + 32.0f, by, 280.0f, 54.0f, 14.0f, focConn ? ACC : RGBA(56, 189, 248, 50));
  text_draw(connecting ? "Connecting..." : "Save & Connect", lx + 172.0f, by + 14.0f, 21, 700,
            focConn ? RGB(10, 14, 24) : RGB(255, 255, 255), 0, 0, ALIGN_CENTER);

  gfx_rrect(lx + 332.0f, by, 220.0f, 54.0f, 14.0f, focDisc ? RGB(239, 68, 68) : RGBA(239, 68, 68, 45));
  text_draw("Disconnect", lx + 442.0f, by + 14.0f, 21, 700, RGB(255, 255, 255), 0, 0, ALIGN_CENTER);

  if (statusMsg[0]) {
    text_draw(statusMsg, lx + 32.0f, by + 76.0f, 20, 600, RGB(226, 232, 240), 0, lw - 64.0f, ALIGN_LEFT);
  }

  /* Right Panel: Playback, Auto-Update & Companion QR */
  float rx = 950.0f, ry = 196.0f, rw = 898.0f, rh = 560.0f;
  glass_draw(rx, ry, rw, rh, 22.0f, 1.0f, 0, 0, NULL);

  char panelTitle[96];
  snprintf(panelTitle, sizeof panelTitle, "Playback & Updates (v%s Native)", update_current_ver());
  text_draw(panelTitle, rx + 32.0f, ry + 26.0f, 26, 700, ACC, 0, 0, ALIGN_LEFT);

  const char *defPl = strcmp(store_get("default_player", "exo"), "vlc") == 0 ? "External (VLC / MX)" : "Built-in Media3 + FFmpeg";
  const char *updCh = strcmp(update_channel(), "beta") == 0 ? "Beta (v3-native)" : "Stable (main)";
  const char *updMsg = update_status_msg();
  char updAct[128];
  if (update_state() == UPD_AVAIL) snprintf(updAct, sizeof updAct, "Install v%s Now", update_avail_ver());
  else if (updMsg && *updMsg) snprintf(updAct, sizeof updAct, "%s", updMsg);
  else snprintf(updAct, sizeof updAct, "Check for Updates");

  const char *rLabels[3] = { "Default VOD Player", "Auto-Update Channel", "Software Update" };
  const char *rVals[3]   = { defPl, updCh, updAct };

  for (int i = 0; i < 3; i++) {
    float iy = ry + 84.0f + i * 82.0f;
    int foc = (!topNav.active && colIdx == 1 && rowRight == i);
    gfx_rrect(rx + 32.0f, iy, rw - 64.0f, 64.0f, 16.0f, foc ? ACC : RGBA(255, 255, 255, 18));
    text_draw(rLabels[i], rx + 56.0f, iy + 18.0f, 21, 600, foc ? RGB(10, 14, 24) : RGB(248, 250, 252), 0, 0, ALIGN_LEFT);
    text_draw(rVals[i], rx + rw - 56.0f, iy + 18.0f, 20, 700, foc ? RGB(10, 14, 24) : ACC, 0, 480.0f, ALIGN_RIGHT);
  }

  /* Companion QR Code */
  if (qrUrl[0]) {
    qr_draw(qrUrl, rx + 32.0f, ry + 346.0f, 180.0f, 16.0f, 12.0f);
    text_draw("Phone Companion", rx + 234.0f, ry + 368.0f, 22, 700, RGB(255, 255, 255), 0, 0, ALIGN_LEFT);
    text_draw("Scan QR code on your phone to type URLs or search.", rx + 234.0f, ry + 406.0f, 18, 500, RGBA(148, 163, 184, 220), 0, rw - 270.0f, ALIGN_LEFT);
    text_draw(qrUrl, rx + 234.0f, ry + 448.0f, 17, 500, ACC, 0, rw - 270.0f, ALIGN_LEFT);
  }
}

void settings_register(void) {
  static Screen sc = {
    .enter = settings_enter,
    .leave = settings_leave,
    .key = settings_key,
    .tick = settings_tick,
    .draw = settings_draw,
    .text = settings_text
  };
  app_register(SCR_SETTINGS, &sc);
}
