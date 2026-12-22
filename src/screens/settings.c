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
#ifdef SB_ANDROIDTV
#include "platform/androidtv/atv.h"
#endif
#include <stdio.h>
#include <string.h>

static OtvConfig cfg;
static Uint32 editorOpenedAt;
static int editingField = -1; /* 0=url, 1=user, 2=pass */
static int colIdx = 0;        /* 0=IPTV Account, 1=Playback & Updates */
static int rowLeft = 0;       /* 0=url, 1=user, 2=pass, 3=Connect, 4=Disconnect */
/* Unified layout for both Beta and Stable: all 7 rows visible, Software Update at top. */
enum { FIRST_RIGHT = -1, LAST_RIGHT = 6, VISIBLE_RIGHT = 7, QR_OFFSET = 192 };
static int rowRight = FIRST_RIGHT;
static int scrollRight = FIRST_RIGHT;   /* top visible row in right panel */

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

#ifdef SB_ANDROIDTV
/* Keep credentials in UTF-8 and apply a completed edit only on the SDL thread. */
static int open_account_editor(void) {
  size_t cap;
  const char *value = active_field_buf(&cap);
  JNIEnv *e = atv_env();
  jmethodID show = atv_method(e, 0, "editAccount", "(I[BI)Z");
  if (!show || !value) return 0;
  jsize n = (jsize)strlen(value);
  jbyteArray data = (*e)->NewByteArray(e, n);
  if (!atv_check(e) || !data) return 0;
  (*e)->SetByteArrayRegion(e, data, 0, n, (const jbyte *)value);
  jboolean ok = (*e)->CallStaticBooleanMethod(e, atv_class(e, 0), show,
                                             editingField, data, (jint)cap - 1);
  (*e)->DeleteLocalRef(e, data);
  return atv_check(e) && ok;
}

static void poll_account_editor(void) {
  JNIEnv *e = atv_env();
  static jmethodID take;
  if (!take) take = atv_method(e, 0, "takeAccountEdit", "()[B");
  if (!take) { editingField = -1; return; }
  jbyteArray result = (*e)->CallStaticObjectMethod(e, atv_class(e, 0), take);
  if (!atv_check(e) || !result) return;
  jsize n = (*e)->GetArrayLength(e, result);
  size_t cap;
  char *dest = active_field_buf(&cap);
  /* Empty array cancels. A field-index prefix permits saving an empty value. */
  if (dest && n > 0 && (size_t)n <= cap) {
    jbyte field;
    (*e)->GetByteArrayRegion(e, result, 0, 1, &field);
    if (field == editingField) {
      (*e)->GetByteArrayRegion(e, result, 1, n - 1, (jbyte *)dest);
      dest[n - 1] = 0;
    }
  }
  (*e)->DeleteLocalRef(e, result);
  editingField = -1;
}
#endif

static void settings_text(const char *utf8) {
#ifdef SB_ANDROIDTV
  return; /* The Android editor owns the complete edit, including paste. */
#endif
  if (editingField < 0 || !utf8) return;
  size_t cap = 0;
  char *buf = active_field_buf(&cap);
  if (!buf) return;
  if (*utf8 == '\b' || *utf8 == 127) { pop_utf8(buf); return; }
  if (strlen(buf) + strlen(utf8) < cap) strcat(buf, utf8);
}

#ifdef OTV_BETA
/* Decide on release so a long press never triggers both actions. */
int settings_update_press(int k, int down, int repeat) {
  static int held;
  static Uint32 start;
  if (topNav.active || colIdx != 1 || rowRight != FIRST_RIGHT || k != K_OK) {
    if (down) held = 0;
    return 0;
  }
  if (down && !repeat) {
    held = 1;
    start = SDL_GetTicks();
  } else if (!down && held) {
    held = 0;
    update_check(SDL_GetTicks() - start >= 450u ? 2 : 1);
  }
  return 1;
}
#endif

static int settings_key(int k) {
  if (editingField >= 0) {
#ifdef SB_ANDROIDTV
    return 1; /* The dialog owns navigation until Done or Cancel. */
#endif
    if (k == K_DEL) {
      size_t cap = 0;
      char *buf = active_field_buf(&cap);
      if (buf) pop_utf8(buf);
      return 1;
    }
    /* A second Enter during the IME animation can cancel the opening request.
       Always let Back dismiss immediately. */
    if (k == K_OK && SDL_GetTicks() - editorOpenedAt < 350u) return 1;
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

  if (k == K_LEFT) {
    if (colIdx == 0) { topnav_focus(TAB_SETTINGS); return 1; }
    colIdx = 0; sound_focus(); return 1;
  }
  if (k == K_RIGHT) { colIdx = 1; sound_focus(); return 1; }

  if (k == K_UP) {
    if (colIdx == 0 && rowLeft > 0) { rowLeft--; sound_focus(); return 1; }
    if (colIdx == 1 && rowRight > FIRST_RIGHT) {
      rowRight--;
      if (rowRight < scrollRight) scrollRight = rowRight;
      sound_focus();
      return 1;
    }
    topnav_focus(TAB_SETTINGS);
    return 1;
  }
  if (k == K_DOWN) {
    if (colIdx == 0 && rowLeft < 4) { rowLeft++; sound_focus(); return 1; }
    if (colIdx == 1 && rowRight < LAST_RIGHT) {
      rowRight++;
      if (rowRight >= scrollRight + VISIBLE_RIGHT) scrollRight = rowRight - VISIBLE_RIGHT + 1;
      sound_focus();
      return 1;
    }
    return 1;
  }

  if (k == K_OK) {
    if (colIdx == 0) {
      if (rowLeft <= 2) {
        editingField = rowLeft;
#ifdef SB_ANDROIDTV
        if (!open_account_editor()) {
          editingField = -1;
          toast("Could not open keyboard", 2500, "ERROR");
        }
#else
        editorOpenedAt = SDL_GetTicks();
        SDL_StartTextInput();
#endif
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
      if (rowRight == FIRST_RIGHT) {
        if (update_state() == UPD_AVAIL) update_start_install();
        else update_check(1);
        return 1;
      }
      if (rowRight == 0) {
        const char *cur = store_get("default_player", "exo");
        store_set("default_player", strcmp(cur, "vlc") == 0 ? "exo" : "vlc");
        sound_play(SND_TOGGLE);
      } else if (rowRight == 1) {
        const char *cur = store_get("dtsMode", "auto");
        const char *nxt = strcmp(cur, "auto") == 0 ? "convert" : (strcmp(cur, "convert") == 0 ? "off" : "auto");
        store_set("dtsMode", nxt);
        sound_play(SND_TOGGLE);
      } else if (rowRight == 2) {
        const char *cur = store_get("live_buf", "balanced");
        const char *nxt = strcmp(cur, "low") == 0 ? "balanced" : (strcmp(cur, "balanced") == 0 ? "high" : "low");
        store_set("live_buf", nxt);
        sound_play(SND_TOGGLE);
      } else if (rowRight == 3) {
        const char *cur = store_get("sub_size", "100");
        const char *nxt = strcmp(cur, "85") == 0 ? "100" : (strcmp(cur, "100") == 0 ? "120" : (strcmp(cur, "120") == 0 ? "140" : "85"));
        store_set("sub_size", nxt);
        sound_play(SND_TOGGLE);
      } else if (rowRight == 4) {
        const char *cur = store_get("sub_pos", "9");
        const char *nxt = strcmp(cur, "6") == 0 ? "9" : (strcmp(cur, "9") == 0 ? "14" : "6");
        store_set("sub_pos", nxt);
        sound_play(SND_TOGGLE);
      } else if (rowRight == 5) {
        const char *cur = store_get("sub_style", "white_outline");
        const char *nxt = strcmp(cur, "white_outline") == 0 ? "yellow_outline" : (strcmp(cur, "yellow_outline") == 0 ? "white_box" : "white_outline");
        store_set("sub_style", nxt);
        sound_play(SND_TOGGLE);
      } else if (rowRight == 6) {
        store_set("poster_badges", strcmp(store_get("poster_badges", "off"), "on") == 0 ? "off" : "on");
        sound_play(SND_TOGGLE);
      } else if (rowRight == 7) {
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
#ifdef SB_ANDROIDTV
  if (editingField >= 0) { poll_account_editor(); return; }
#endif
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

#define OTV_CYAN RGB(0, 229, 255)
#define OTV_WHITE_EDGE RGBA(255, 255, 255, 230)

static void draw_focus_ring(float x, float y, float w, float h, float r) {
  gfx_ring_out(x, y, w, h, r, 3.0f, OTV_CYAN);
  gfx_ring(x + 1.0f, y + 1.0f, w - 2.0f, h - 2.0f, r > 1.0f ? r - 1.0f : r, 1.4f, OTV_WHITE_EDGE);
}

static void draw_obsidian_card(float x, float y, float w, float h, float r) {
  gfx_rrect(x, y, w, h, r, RGBA(11, 14, 22, 232));
  gfx_ring(x, y, w, h, r, 1.2f, RGBA(255, 255, 255, 20));
}

static void draw_field(const char *label, const char *val, int mask, float x, float y, float w, int focused, int editing) {
  text_draw(label, x, y, 18, 600, (focused || editing) ? OTV_CYAN : RGBA(148, 163, 184, 220), 0, 0, ALIGN_LEFT);
  float by = y + 26.0f;
  gfx_rrect(x, by, w, 54.0f, 14.0f, editing ? RGB(10, 32, 44) : (focused ? RGB(15, 24, 38) : RGB(18, 22, 34)));
  if (focused || editing) draw_focus_ring(x, by, w, 54.0f, 14.0f);
  else gfx_ring(x, by, w, 54.0f, 14.0f, 1.0f, RGBA(255, 255, 255, 26));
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
  /* Offset cleanly past slim left-rail sidebar (~76px wide) */
  text_draw("Settings", 108.0f, 56.0f, 38, 700, RGB(255, 255, 255), 0, 0, ALIGN_LEFT);

  /* Left Panel: IPTV Xtream Login */
  float lx = 108.0f, ly = 126.0f, lw = 820.0f, lh = 560.0f + QR_OFFSET;
  draw_obsidian_card(lx, ly, lw, lh, 22.0f);
  text_draw("IPTV Xtream Account", lx + 32.0f, ly + 26.0f, 26, 700, OTV_CYAN, 0, 0, ALIGN_LEFT);

  draw_field("Server URL (e.g. http://provider.com:8080)", cfg.serverUrl, 0, lx + 32.0f, ly + 74.0f, lw - 64.0f, !topNav.active && colIdx == 0 && rowLeft == 0, editingField == 0);
  draw_field("Username", cfg.username, 0, lx + 32.0f, ly + 170.0f, lw - 64.0f, !topNav.active && colIdx == 0 && rowLeft == 1, editingField == 1);
  draw_field("Password", cfg.password, 1, lx + 32.0f, ly + 266.0f, lw - 64.0f, !topNav.active && colIdx == 0 && rowLeft == 2, editingField == 2);

  /* Connect & Disconnect buttons */
  float by = ly + 372.0f;
  int focConn = (!topNav.active && colIdx == 0 && rowLeft == 3);
  int focDisc = (!topNav.active && colIdx == 0 && rowLeft == 4);
  gfx_rrect(lx + 32.0f, by, 280.0f, 54.0f, 14.0f, focConn ? OTV_CYAN : RGBA(0, 229, 255, 42));
  if (focConn) draw_focus_ring(lx + 32.0f, by, 280.0f, 54.0f, 14.0f);
  text_draw(connecting ? "Connecting..." : "Save & Connect", lx + 172.0f, by + 14.0f, 21, 700,
            focConn ? RGB(8, 12, 20) : RGB(255, 255, 255), 0, 0, ALIGN_CENTER);

  gfx_rrect(lx + 332.0f, by, 220.0f, 54.0f, 14.0f, focDisc ? RGB(239, 68, 68) : RGBA(239, 68, 68, 45));
  if (focDisc) draw_focus_ring(lx + 332.0f, by, 220.0f, 54.0f, 14.0f);
  text_draw("Disconnect", lx + 442.0f, by + 14.0f, 21, 700, RGB(255, 255, 255), 0, 0, ALIGN_CENTER);

  if (statusMsg[0]) {
    text_draw(statusMsg, lx + 32.0f, by + 76.0f, 20, 600, RGB(226, 232, 240), 0, lw - 64.0f, ALIGN_LEFT);
  }

  /* Right Panel: Playback, Auto-Update & Companion QR */
  float rx = 964.0f, ry = 126.0f, rw = 892.0f, rh = 560.0f + QR_OFFSET;
  draw_obsidian_card(rx, ry, rw, rh, 22.0f);

  char panelTitle[96];
  snprintf(panelTitle, sizeof panelTitle, "Playback & Updates");
  text_draw(panelTitle, rx + 32.0f, ry + 26.0f, 26, 700, OTV_CYAN, 0, 0, ALIGN_LEFT);

  const char *defPl = strcmp(store_get("default_player", "exo"), "vlc") == 0 ? "External (VLC / MX)" : "Built-in Media3 + FFmpeg";
  const char *dtsRaw = store_get("dtsMode", "auto");
  const char *dtsVal = strcmp(dtsRaw, "convert") == 0 ? "Convert (PCM)" : (strcmp(dtsRaw, "off") == 0 ? "Off (Passthrough)" : "Auto (FFmpeg)");
  const char *bufRaw = store_get("live_buf", "balanced");
  const char *bufVal = strcmp(bufRaw, "low") == 0 ? "Low Latency" : (strcmp(bufRaw, "high") == 0 ? "High Stability" : "Balanced");
  const char *szRaw  = store_get("sub_size", "100");
  char szVal[16];
  snprintf(szVal, sizeof szVal, "%s%%", szRaw);
  const char *posRaw = store_get("sub_pos", "9");
  const char *posVal = strcmp(posRaw, "6") == 0 ? "Low (6%)" : (strcmp(posRaw, "14") == 0 ? "High (14%)" : "Default (9%)");
  const char *styRaw = store_get("sub_style", "white_outline");
  const char *styVal = strcmp(styRaw, "yellow_outline") == 0 ? "Yellow / Outline" : (strcmp(styRaw, "white_box") == 0 ? "White / Soft Box" : "White / Outline");
  const char *updCh = strcmp(store_get("poster_badges", "off"), "on") == 0 ? "On (Cached)" : "Off";
  const char *updMsg = update_status_msg();
  char updAct[128];
  if (update_state() == UPD_AVAIL) snprintf(updAct, sizeof updAct, "Install v%s Now", update_avail_ver());
  else if (updMsg && *updMsg) snprintf(updAct, sizeof updAct, "%s", updMsg);
  else snprintf(updAct, sizeof updAct, "Check for Updates");

#ifdef OTV_BETA
  snprintf(updAct, sizeof updAct, "Check for updates");
#endif
  const char *rLabels[8] = {
    "Default VOD Player",
    "Audio / DTS Mode",
    "Live TV Buffer",
    "Subtitle Size",
    "Subtitle Position",
    "Subtitle Style",
    "Poster Rating Badges",
    "Software Update"
  };
  const char *rVals[8] = { defPl, dtsVal, bufVal, szVal, posVal, styVal, updCh, updAct };

  char pageHint[32];
  snprintf(pageHint, sizeof pageHint, "%d / %d", rowRight - FIRST_RIGHT + 1, LAST_RIGHT - FIRST_RIGHT + 1);
  text_draw(pageHint, rx + rw - 32.0f, ry + 30.0f, 18, 600, RGBA(148, 163, 184, 180), 0, 0, ALIGN_RIGHT);

  for (int v = 0; v < VISIBLE_RIGHT; v++) {
    int row = scrollRight + v;
    int i = row == -1 ? 7 : row;
    if (i >= 8) break;
    float iy = ry + 78.0f + v * 64.0f;
    int foc = (!topNav.active && colIdx == 1 && rowRight == row);
    gfx_rrect(rx + 32.0f, iy, rw - 64.0f, 54.0f, 14.0f, foc ? RGBA(12, 34, 46, 240) : RGBA(18, 22, 34, 210));
    if (foc) draw_focus_ring(rx + 32.0f, iy, rw - 64.0f, 54.0f, 14.0f);
    else gfx_ring(rx + 32.0f, iy, rw - 64.0f, 54.0f, 14.0f, 1.0f, RGBA(255, 255, 255, 22));
    text_draw(rLabels[i], rx + 52.0f, iy + 14.0f, 20, 600, foc ? RGB(255, 255, 255) : RGB(226, 232, 240), 0, 0, ALIGN_LEFT);
    text_draw(rVals[i], rx + rw - 52.0f, iy + 14.0f, 19, 700, OTV_CYAN, 0, 420.0f, ALIGN_RIGHT);
  }

  /* Companion QR Code */
  ry += QR_OFFSET;
  if (qrUrl[0]) {
    qr_draw(qrUrl, rx + 32.0f, ry + 346.0f, 180.0f, 16.0f, 12.0f);
    text_draw("Phone Companion", rx + 234.0f, ry + 368.0f, 22, 700, RGB(255, 255, 255), 0, 0, ALIGN_LEFT);
    text_draw("Scan QR code on your phone to type URLs or search.", rx + 234.0f, ry + 406.0f, 18, 500, RGBA(148, 163, 184, 220), 0, rw - 270.0f, ALIGN_LEFT);
    text_draw(qrUrl, rx + 234.0f, ry + 448.0f, 17, 500, OTV_CYAN, 0, rw - 270.0f, ALIGN_LEFT);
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
