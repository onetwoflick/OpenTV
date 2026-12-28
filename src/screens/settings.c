#include "core/app.h"
#include "core/keys.h"
#include "core/lang.h"
#include "core/store.h"
#include "core/stremio.h"
#include "core/update.h"
#include "core/video.h"
#include "core/xtream.h"
#include "core/httpd.h"
#include "platform/plat.h"
#include "ui/gfx.h"
#include "ui/glass.h"
#include "ui/img.h"
#include "ui/qr.h"
#include "ui/text.h"
#include "ui/sound.h"
#include <SDL2/SDL.h>
#ifdef SB_ANDROIDTV
#include "platform/androidtv/atv.h"
#endif
#include <stdio.h>
#include <string.h>

#define OTV_CYAN RGB(0, 229, 255)
#define OTV_OBS  RGBA(11, 14, 22, 234)

enum {
  CAT_PLAYBACK = 0,
  CAT_SUBTITLES,
  CAT_DISPLAY,
  CAT_SOURCES,
  CAT_ACCOUNT,
  CAT_STORAGE,
  CAT_COUNT
};

static const char *CAT_NAMES[CAT_COUNT] = {
  "Playback & Video",
  "Subtitles & Audio",
  "Interface & Display",
  "Catalogs & Addons",
  "Account & Sync",
  "Storage & About"
};

static const char *CAT_DESCS[CAT_COUNT] = {
  "Engine, buffering, recovery, and episode continuity",
  "Caption appearance, placement, and live visual preview",
  "Home hero banner, poster badges, and motion polish",
  "Built-in catalogs, synced addon master/row toggles, and stream defaults",
  "Xtream IPTV, Stremio login/addon sync, and phone companion",
  "Image cache controls, version info, and software updates"
};

/* Flattened Catalog Manager entries for Settings > Catalogs & Addons */
typedef struct {
  int  isMaster;   /* 1 = addon master toggle, 0 = individual catalog row */
  int  addonIdx;   /* index into stremio_addon_get() */
  int  catIdx;     /* index into stremio_catalog_get() */
} CatMgrRow;

#define CAT_MGR_MAX 64
static CatMgrRow cmRows[CAT_MGR_MAX];
static int       cmCount = 0;
static int       srcScroll = 0;

static void rebuild_cat_mgr(void) {
  stremio_init();
  cmCount = 0;
  int na = stremio_addon_count();
  for (int a = 0; a < na && cmCount < CAT_MGR_MAX; a++) {
    if (stremio_addon_cat_count(a) <= 0) continue;
    const StremioAddon *ad = stremio_addon_get(a);
    if (!ad) continue;
    cmRows[cmCount].isMaster = 1;
    cmRows[cmCount].addonIdx = a;
    cmRows[cmCount].catIdx = -1;
    cmCount++;
    int nc = stremio_catalog_count();
    for (int c = 0; c < nc && cmCount < CAT_MGR_MAX; c++) {
      const StremioCatalog *sc = stremio_catalog_get(c);
      if (!sc || strcmp(sc->baseUrl, ad->baseUrl) != 0) continue;
      cmRows[cmCount].isMaster = 0;
      cmRows[cmCount].addonIdx = a;
      cmRows[cmCount].catIdx = c;
      cmCount++;
    }
  }
}

static int cat_row_count(int c) {
  switch (c) {
    case CAT_PLAYBACK:  return 5;
    case CAT_SUBTITLES: return 6;
    case CAT_DISPLAY:   return 4;
    case CAT_SOURCES:   rebuild_cat_mgr(); return 3 + cmCount;
    case CAT_ACCOUNT:   return 11;
    case CAT_STORAGE:   return 4;
    default:            return 0;
  }
}

static const char *AUDIO_PRI_CODES[] = {
  "ml", "en", "hi", "ta", "te", "kn", "es", "fr", "ja", "ko", "ar", "orig"
};
#define AUDIO_PRI_COUNT ((int)(sizeof(AUDIO_PRI_CODES) / sizeof(AUDIO_PRI_CODES[0])))

static const char *AUDIO_SEC_CODES[] = {
  "ml", "en", "hi", "ta", "te", "kn", "es", "fr", "ja", "ko", "ar", "orig", "off"
};
#define AUDIO_SEC_COUNT ((int)(sizeof(AUDIO_SEC_CODES) / sizeof(AUDIO_SEC_CODES[0])))

static const char *SUB_DEF_CODES[] = {
  "off", "en", "ml", "hi", "ta", "te", "kn", "es", "fr", "ja", "ko", "ar"
};
#define SUB_DEF_COUNT ((int)(sizeof(SUB_DEF_CODES) / sizeof(SUB_DEF_CODES[0])))

static const char *cycle_lang(const char *const *codes, int count, const char *cur) {
  if (!cur || !*cur) return codes[0];
  const char *iso = lang_iso2(cur);
  for (int i = 0; i < count; i++) {
    if (strcmp(codes[i], iso) == 0 || strcmp(codes[i], cur) == 0) {
      return codes[(i + 1) % count];
    }
  }
  return codes[0];
}

static void push_audio_pref(void) {
  const char *pri = store_get(PREF_AUDIO_PRIMARY, PREF_AUDIO_PRIMARY_DEFAULT);
  if (!pri || !*pri || strcmp(pri, "orig") == 0 || strcmp(pri, "off") == 0) {
    video_set_preferred_audio("");
  } else {
    video_set_preferred_audio(lang_iso2(pri));
  }
}

static void push_text_pref(void) {
  const char *sub = store_get(PREF_SUBTITLE_DEFAULT, PREF_SUBTITLE_DEFAULT_VAL);
  if (!sub || !*sub || strcmp(sub, "off") == 0) {
    video_set_preferred_text("off");
  } else {
    video_set_preferred_text(lang_iso2(sub));
  }
}

static OtvConfig cfg;
static char stEmail[160];
static char stPass[128];
static char stKey[256];
static int  stBusy = 0;
static int  editingStremio = 0; /* 0 = Xtream field, 1 = Stremio field */
#ifndef SB_ANDROIDTV
static Uint32 editorOpenedAt;
#endif
static int editingField = -1; /* 0=url/email, 1=user/pass, 2=pass/authKey */
static int catIdx = CAT_PLAYBACK;
static int inRight = 0;       /* 0 = category rail, 1 = right pane */
static int rowIdx = 0;

static int connecting = 0;
static int phoneSeq = 0;
static char statusMsg[256];
static char qrUrl[512];

#ifndef SB_ANDROIDTV
static void pop_utf8(char *buf) {
  size_t n = strlen(buf);
  if (n > 0) {
    n--;
    while (n > 0 && (buf[n] & 0xc0) == 0x80) n--;
    buf[n] = 0;
  }
}
#endif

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

static void on_st_sync(int ok, const char *err, int nAddons, int nStream, int nCat, void *ud) {
  (void)ud; (void)nAddons;
  stBusy = 0;
  if (ok) {
    char msg[96];
    snprintf(msg, sizeof msg, "Synced %d stream · %d catalog addons", nStream, nCat);
    toast(msg, 2600, "STREMIO");
  } else {
    toast((err && *err) ? err : "Stremio sync failed", 2600, "ERROR");
  }
}

static void on_st_login(int ok, const char *err, void *ud) {
  (void)ud;
  if (ok) {
    stPass[0] = 0;
    snprintf(stKey, sizeof stKey, "%s", stremio_auth_key());
    stremio_sync_addons(on_st_sync, NULL);
  } else {
    stBusy = 0;
    toast((err && *err) ? err : "Stremio login failed", 2600, "ERROR");
  }
}

static void settings_enter(const void *p) {
  (void)p;
  stremio_init();
  snprintf(stEmail, sizeof stEmail, "%s", stremio_email());
  snprintf(stKey, sizeof stKey, "%s", stremio_auth_key());
  stPass[0] = 0;
  stBusy = 0;
  editingStremio = 0;
  xtream_load_config(&cfg);
  editingField = -1;
  SDL_StopTextInput();
  connecting = 0;
  statusMsg[0] = 0;
  if (cfg.configured) {
    snprintf(statusMsg, sizeof statusMsg, "Connected (%s)", cfg.expiry[0] ? cfg.expiry : "Active");
  }
  if (catIdx < 0 || catIdx >= CAT_COUNT) catIdx = CAT_PLAYBACK;
  if (rowIdx < 0 || rowIdx >= cat_row_count(catIdx)) rowIdx = 0;
  httpd_start();
  if (!httpd_url("", qrUrl, sizeof qrUrl)) qrUrl[0] = 0;
  phoneSeq = httpd_typed(0, NULL, 0);
}

static void settings_leave(void) {
  editingField = -1;
  SDL_StopTextInput();
}

static char *active_field_buf(size_t *cap) {
  if (editingStremio) {
    if (editingField == 0) { *cap = sizeof stEmail; return stEmail; }
    if (editingField == 1) { *cap = sizeof stPass;  return stPass; }
    if (editingField == 2) { *cap = sizeof stKey;   return stKey; }
    *cap = 0;
    return NULL;
  }
  if (editingField == 0) { *cap = sizeof cfg.serverUrl; return cfg.serverUrl; }
  if (editingField == 1) { *cap = sizeof cfg.username; return cfg.username; }
  if (editingField == 2) { *cap = sizeof cfg.password; return cfg.password; }
  *cap = 0;
  return NULL;
}

#ifdef SB_ANDROIDTV
static int open_account_editor(void) {
  size_t cap;
  const char *value = active_field_buf(&cap);
  JNIEnv *e = atv_env();
  jmethodID show = atv_method(e, 0, "editAccount", "(I[BI)Z");
  if (!show || !value) return 0;
  int fieldId = editingStremio ? (3 + editingField) : editingField;
  jsize n = (jsize)strlen(value);
  jbyteArray data = (*e)->NewByteArray(e, n);
  if (!atv_check(e) || !data) return 0;
  (*e)->SetByteArrayRegion(e, data, 0, n, (const jbyte *)value);
  jboolean ok = (*e)->CallStaticBooleanMethod(e, atv_class(e, 0), show,
                                             fieldId, data, (jint)cap - 1);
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
  int expectedId = editingStremio ? (3 + editingField) : editingField;
  if (dest && n > 0 && (size_t)n <= cap) {
    jbyte field;
    (*e)->GetByteArrayRegion(e, result, 0, 1, &field);
    if (field == expectedId) {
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
  (void)utf8;
  return;
#else
  if (editingField < 0 || !utf8) return;
  size_t cap = 0;
  char *buf = active_field_buf(&cap);
  if (!buf) return;
  if (*utf8 == '\b' || *utf8 == 127) { pop_utf8(buf); return; }
  if (strlen(buf) + strlen(utf8) < cap) strcat(buf, utf8);
#endif
}

#ifdef OTV_BETA
int settings_update_press(int k, int down, int repeat) {
  static int held;
  static Uint32 start;
  if (topNav.active || !inRight || catIdx != CAT_STORAGE || rowIdx != 2 || k != K_OK) {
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

static void toggle_on_off(const char *key, const char *def) {
  const char *cur = store_get(key, def);
  store_set(key, strcmp(cur, "on") == 0 ? "off" : "on");
  sound_play(SND_TOGGLE);
}

static void activate_right_row(int c, int r) {
  if (c == CAT_PLAYBACK) {
    if (r == 0) {
      const char *cur = store_get("default_player", "exo");
      store_set("default_player", strcmp(cur, "vlc") == 0 ? "exo" : "vlc");
      sound_play(SND_TOGGLE);
    } else if (r == 1) {
      const char *cur = store_get("dtsMode", "auto");
      const char *nxt = strcmp(cur, "auto") == 0 ? "convert" : (strcmp(cur, "convert") == 0 ? "off" : "auto");
      store_set("dtsMode", nxt);
      sound_play(SND_TOGGLE);
    } else if (r == 2) {
      const char *cur = store_get("live_buf", "balanced");
      const char *nxt = strcmp(cur, "low") == 0 ? "balanced" : (strcmp(cur, "balanced") == 0 ? "high" : "low");
      store_set("live_buf", nxt);
      sound_play(SND_TOGGLE);
    } else if (r == 3) {
      toggle_on_off("autoplay_next", "on");
    } else if (r == 4) {
      toggle_on_off("auto_recover", "on");
    }
  } else if (c == CAT_SUBTITLES) {
    if (r == 0) {
      const char *cur = store_get(PREF_AUDIO_PRIMARY, PREF_AUDIO_PRIMARY_DEFAULT);
      const char *nxt = cycle_lang(AUDIO_PRI_CODES, AUDIO_PRI_COUNT, cur);
      store_set(PREF_AUDIO_PRIMARY, nxt);
      store_checkpoint();
      push_audio_pref();
      sound_play(SND_TOGGLE);
    } else if (r == 1) {
      const char *cur = store_get(PREF_AUDIO_SECONDARY, PREF_AUDIO_SECONDARY_DEFAULT);
      const char *nxt = cycle_lang(AUDIO_SEC_CODES, AUDIO_SEC_COUNT, cur);
      store_set(PREF_AUDIO_SECONDARY, nxt);
      store_checkpoint();
      push_audio_pref();
      sound_play(SND_TOGGLE);
    } else if (r == 2) {
      const char *cur = store_get(PREF_SUBTITLE_DEFAULT, PREF_SUBTITLE_DEFAULT_VAL);
      const char *nxt = cycle_lang(SUB_DEF_CODES, SUB_DEF_COUNT, cur);
      store_set(PREF_SUBTITLE_DEFAULT, nxt);
      store_checkpoint();
      push_text_pref();
      sound_play(SND_TOGGLE);
    } else if (r == 3) {
      const char *cur = store_get("sub_size", "100");
      const char *nxt = strcmp(cur, "85") == 0 ? "100" : (strcmp(cur, "100") == 0 ? "120" : (strcmp(cur, "120") == 0 ? "140" : "85"));
      store_set("sub_size", nxt);
      store_checkpoint();
      sound_play(SND_TOGGLE);
    } else if (r == 4) {
      const char *cur = store_get("sub_pos", "9");
      const char *nxt = strcmp(cur, "6") == 0 ? "9" : (strcmp(cur, "9") == 0 ? "14" : "6");
      store_set("sub_pos", nxt);
      store_checkpoint();
      sound_play(SND_TOGGLE);
    } else if (r == 5) {
      const char *cur = store_get("sub_style", "white_outline");
      const char *nxt = strcmp(cur, "white_outline") == 0 ? "yellow_outline" : (strcmp(cur, "yellow_outline") == 0 ? "white_box" : "white_outline");
      store_set("sub_style", nxt);
      store_checkpoint();
      sound_play(SND_TOGGLE);
    }
  } else if (c == CAT_DISPLAY) {
    if (r == 0) toggle_on_off("hero_banner", "on");
    else if (r == 1) toggle_on_off("poster_badges", "off");
    else if (r == 2) toggle_on_off("quality_badges", "on");
    else if (r == 3) toggle_on_off("smooth_anim", "on");
  } else if (c == CAT_SOURCES) {
    if (r == 0) {
      const char *cur = store_get("live_aspect", "auto");
      const char *nxt = strcmp(cur, "auto") == 0 ? "fill" : (strcmp(cur, "fill") == 0 ? "zoom" : "auto");
      store_set("live_aspect", nxt);
      sound_play(SND_TOGGLE);
    } else if (r == 1) {
      toggle_on_off("quality_badges", "on");
    } else if (r == 2) {
      toggle_on_off("preload_search", "on");
    } else if (r >= 3) {
      rebuild_cat_mgr();
      int mi = r - 3;
      if (mi >= 0 && mi < cmCount) {
        if (cmRows[mi].isMaster) stremio_addon_toggle_all_cats(cmRows[mi].addonIdx);
        else stremio_catalog_toggle(cmRows[mi].catIdx);
        sound_play(SND_TOGGLE);
      }
    }
  } else if (c == CAT_ACCOUNT) {
    if (r <= 2) {
      editingStremio = 0;
      editingField = r;
#ifdef SB_ANDROIDTV
      if (!open_account_editor()) {
        editingField = -1;
        toast("Could not open keyboard", 2500, "ERROR");
      }
#else
      editorOpenedAt = SDL_GetTicks();
      SDL_StartTextInput();
#endif
    } else if (r == 3 && !connecting) {
      connecting = 1;
      snprintf(statusMsg, sizeof statusMsg, "Authenticating...");
      xtream_authenticate(&cfg, on_auth_done, NULL);
    } else if (r == 4) {
      xtream_clear_config();
      memset(&cfg, 0, sizeof cfg);
      snprintf(statusMsg, sizeof statusMsg, "Disconnected");
      toast("IPTV Disconnected", 2200, "IPTV");
    } else if (r >= 5 && r <= 7) {
      editingStremio = 1;
      editingField = r - 5;
#ifdef SB_ANDROIDTV
      if (!open_account_editor()) {
        editingField = -1;
        toast("Could not open keyboard", 2500, "ERROR");
      }
#else
      editorOpenedAt = SDL_GetTicks();
      SDL_StartTextInput();
#endif
    } else if (r == 8 && !stBusy) {
      stBusy = 1;
      if (stKey[0] && !stPass[0]) {
        stremio_set_auth_key(stKey);
        stremio_sync_addons(on_st_sync, NULL);
      } else {
        stremio_login(stEmail, stPass, on_st_login, NULL);
      }
    } else if (r == 9 && !stBusy) {
      stBusy = 1;
      if (stKey[0]) stremio_set_auth_key(stKey);
      stremio_sync_addons(on_st_sync, NULL);
    } else if (r == 10) {
      stremio_logout();
      stEmail[0] = 0; stPass[0] = 0; stKey[0] = 0;
      toast("Stremio signed out", 2000, "STREMIO");
    }
  } else if (c == CAT_STORAGE) {
    if (r == 0) {
      img_release_all();
      toast("Image cache cleared", 2200, "CACHE");
      sound_play(SND_TOGGLE);
    } else if (r == 2) {
      if (update_state() == UPD_AVAIL) update_start_install();
      else update_check(1);
    }
  }
}

static int settings_key(int k) {
  if (editingField >= 0) {
#ifdef SB_ANDROIDTV
    return 1;
#else
    if (k == K_DEL) {
      size_t cap = 0;
      char *buf = active_field_buf(&cap);
      if (buf) pop_utf8(buf);
      return 1;
    }
    if (k == K_OK && SDL_GetTicks() - editorOpenedAt < 350u) return 1;
    if (k == K_BACK || k == K_OK) {
      editingField = -1;
      SDL_StopTextInput();
      return 1;
    }
    if (k == K_DOWN || k == K_UP) {
      editingField = -1;
      SDL_StopTextInput();
    } else {
      return 1;
    }
#endif
  }

  if (k == K_BACK) {
    if (inRight) {
      inRight = 0;
      sound_focus();
      return 1;
    }
    app_back();
    return 1;
  }

  if (!inRight) {
    if (k == K_RIGHT || k == K_OK) {
      inRight = 1;
      rowIdx = 0;
      sound_focus();
      return 1;
    }
    if (k == K_UP) {
      if (catIdx > 0) {
        catIdx--;
        rowIdx = 0;
        sound_focus();
      } else {
        topnav_focus(TAB_SETTINGS);
      }
      return 1;
    }
    if (k == K_DOWN && catIdx + 1 < CAT_COUNT) {
      catIdx++;
      rowIdx = 0;
      sound_focus();
      return 1;
    }
    return 1;
  }

  /* Inside right pane: 2D grid navigation for Account & Sync */
  if (catIdx == CAT_ACCOUNT) {
    if (k == K_OK) {
      activate_right_row(catIdx, rowIdx);
      return 1;
    }
    if (k == K_LEFT) {
      switch (rowIdx) {
        case 2: rowIdx = 1; sound_focus(); break;   /* Password -> Username */
        case 4: rowIdx = 3; sound_focus(); break;   /* Disconnect -> Save & Connect */
        case 6: rowIdx = 5; sound_focus(); break;   /* Stremio Password -> Stremio Email */
        case 9: rowIdx = 8; sound_focus(); break;   /* Sync Addons -> Sign In */
        case 10: rowIdx = 9; sound_focus(); break;  /* Sign Out -> Sync Addons */
        default: inRight = 0; sound_focus(); break; /* Left column -> Category rail */
      }
      return 1;
    }
    if (k == K_RIGHT) {
      switch (rowIdx) {
        case 1: rowIdx = 2; sound_focus(); break;   /* Username -> Password */
        case 3: rowIdx = 4; sound_focus(); break;   /* Save & Connect -> Disconnect */
        case 5: rowIdx = 6; sound_focus(); break;   /* Stremio Email -> Stremio Password */
        case 8: rowIdx = 9; sound_focus(); break;   /* Sign In -> Sync Addons */
        case 9: rowIdx = 10; sound_focus(); break;  /* Sync Addons -> Sign Out */
        default: break;
      }
      return 1;
    }
    if (k == K_UP) {
      switch (rowIdx) {
        case 0: topnav_focus(TAB_SETTINGS); break;
        case 1: case 2: rowIdx = 0; sound_focus(); break;
        case 3: rowIdx = 1; sound_focus(); break;
        case 4: rowIdx = 2; sound_focus(); break;
        case 5: rowIdx = 3; sound_focus(); break;
        case 6: rowIdx = 4; sound_focus(); break;
        case 7: rowIdx = 5; sound_focus(); break;
        case 8: case 9: case 10: rowIdx = 7; sound_focus(); break;
        default: break;
      }
      return 1;
    }
    if (k == K_DOWN) {
      switch (rowIdx) {
        case 0: rowIdx = 1; sound_focus(); break;
        case 1: rowIdx = 3; sound_focus(); break;
        case 2: rowIdx = 4; sound_focus(); break;
        case 3: rowIdx = 5; sound_focus(); break;
        case 4: rowIdx = 6; sound_focus(); break;
        case 5: case 6: rowIdx = 7; sound_focus(); break;
        case 7: rowIdx = 8; sound_focus(); break;
        default: break;
      }
      return 1;
    }
    return 1;
  }

  /* Inside right pane (single-column categories) */
  int maxR = cat_row_count(catIdx);
  if (k == K_LEFT) {
    inRight = 0;
    sound_focus();
    return 1;
  }
  if (k == K_UP) {
    if (rowIdx > 0) {
      rowIdx--;
      if (catIdx == CAT_SOURCES && rowIdx < srcScroll) srcScroll = rowIdx;
      sound_focus();
    } else {
      topnav_focus(TAB_SETTINGS);
    }
    return 1;
  }
  if (k == K_DOWN) {
    if (rowIdx + 1 < maxR) {
      rowIdx++;
      if (catIdx == CAT_SOURCES && rowIdx >= srcScroll + 7) srcScroll = rowIdx - 6;
      sound_focus();
    }
    return 1;
  }
  if (k == K_RIGHT) {
    if (catIdx == CAT_PLAYBACK || catIdx == CAT_SUBTITLES || catIdx == CAT_DISPLAY || catIdx == CAT_SOURCES) {
      activate_right_row(catIdx, rowIdx);
    }
    return 1;
  }
  if (k == K_OK) {
    activate_right_row(catIdx, rowIdx);
    return 1;
  }
  return 1;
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
    int target = (editingField >= 0) ? editingField : (inRight && catIdx == CAT_ACCOUNT && rowIdx <= 2) ? rowIdx : -1;
    if (target == 0) snprintf(cfg.serverUrl, sizeof cfg.serverUrl, "%s", pbuf);
    else if (target == 1) snprintf(cfg.username, sizeof cfg.username, "%s", pbuf);
    else if (target == 2) snprintf(cfg.password, sizeof cfg.password, "%s", pbuf);
    if (target >= 0) toast("Received from phone", 1800, "PHONE");
  }
}

static void draw_obsidian_card(float x, float y, float w, float h, float r) {
  gfx_rrect(x, y, w, h, r, OTV_OBS);
  gfx_ring(x, y, w, h, r, 1.2f, RGBA(255, 255, 255, 22));
}

static void draw_switch_pill(float rx, float cy, int on, int focused) {
  float sw = 68.0f, sh = 34.0f;
  float sx = rx - sw, sy = cy - sh * 0.5f;
  uint32_t bg = on ? (focused ? OTV_CYAN : RGBA(0, 229, 255, 195)) : RGBA(255, 255, 255, 38);
  gfx_rrect(sx, sy, sw, sh, 17.0f, bg);
  float kx = on ? (sx + sw - 17.0f) : (sx + 17.0f);
  gfx_circle(kx, cy, 12.0f, on ? RGB(8, 12, 20) : RGB(226, 232, 240));
}

static void draw_value_pill(float rx, float cy, const char *val, int focused) {
  float tw = text_width(val, 18, 700, 0);
  float pw = tw + 34.0f;
  if (pw > 340.0f) pw = 340.0f;
  float ph = 38.0f;
  float px = rx - pw, py = cy - ph * 0.5f;
  gfx_rrect(px, py, pw, ph, 19.0f, focused ? OTV_CYAN : RGBA(0, 229, 255, 30));
  if (!focused) gfx_ring(px, py, pw, ph, 19.0f, 1.0f, RGBA(0, 229, 255, 95));
  text_draw(val, px + pw * 0.5f, py + 8.0f, 18, 700, focused ? RGB(8, 12, 20) : OTV_CYAN, 0, pw - 20.0f, ALIGN_CENTER);
}

static void draw_setting_row_h(float x, float y, float w, float h, const char *label, const char *desc,
                               int isToggle, int toggleOn, const char *pillVal, int focused) {
  gfx_rrect(x, y, w, h, 16.0f, focused ? RGBA(14, 34, 48, 242) : RGBA(20, 25, 38, 190));
  if (focused) gfx_focus_ring(x, y, w, h, 16.0f, OTV_CYAN);
  else gfx_ring(x, y, w, h, 16.0f, 1.0f, RGBA(255, 255, 255, 18));

  float titleY = (h < 78.0f) ? (y + 12.0f) : (y + 17.0f);
  float descY  = (h < 78.0f) ? (y + 40.0f) : (y + 48.0f);
  text_draw(label, x + 28.0f, titleY, h < 78.0f ? 20 : 21, 700, focused ? RGB(255, 255, 255) : RGB(236, 240, 246), 0, w - 320.0f, ALIGN_LEFT);
  if (desc && *desc) {
    text_draw(desc, x + 28.0f, descY, 15, 500, RGBA(148, 163, 184, 215), 0, w - 320.0f, ALIGN_LEFT);
  }
  if (isToggle) {
    draw_switch_pill(x + w - 28.0f, y + h * 0.5f, toggleOn, focused);
  } else if (pillVal && *pillVal) {
    draw_value_pill(x + w - 28.0f, y + h * 0.5f, pillVal, focused);
  }
}

static void draw_setting_row(float x, float y, float w, const char *label, const char *desc,
                             int isToggle, int toggleOn, const char *pillVal, int focused) {
  draw_setting_row_h(x, y, w, 84.0f, label, desc, isToggle, toggleOn, pillVal, focused);
}

static void draw_account_field(float x, float y, float w, const char *label, const char *val, int mask, int focused, int editing) {
  float h = 68.0f;
  gfx_rrect(x, y, w, h, 14.0f, editing ? RGB(10, 32, 46) : (focused ? RGBA(14, 34, 48, 242) : RGBA(20, 25, 38, 190)));
  if (focused || editing) gfx_focus_ring(x, y, w, h, 14.0f, OTV_CYAN);
  else gfx_ring(x, y, w, h, 14.0f, 1.0f, RGBA(255, 255, 255, 20));

  text_draw(label, x + 24.0f, y + 10.0f, 15, 600, (focused || editing) ? OTV_CYAN : RGBA(148, 163, 184, 220), 0, 0, ALIGN_LEFT);
  char disp[160];
  if (mask && val && *val) {
    size_t len = strlen(val);
    if (len > 32) len = 32;
    memset(disp, '*', len);
    disp[len] = 0;
  } else {
    snprintf(disp, sizeof disp, "%s", (val && *val) ? val : "(press OK for TV keyboard)");
  }
  text_draw(disp, x + 24.0f, y + 32.0f, 20, 500, (val && *val) ? RGB(248, 250, 252) : RGBA(148, 163, 184, 150), 0, w - 48.0f, ALIGN_LEFT);
}

static void draw_sub_preview(float x, float y, float w, float h) {
  gfx_rrect_v(x, y, w, h, 18.0f, RGB(22, 28, 42), RGB(10, 13, 20));
  gfx_ring(x, y, w, h, 18.0f, 1.0f, RGBA(255, 255, 255, 24));
  text_draw("LIVE SUBTITLE PREVIEW", x + 26.0f, y + 18.0f, 14, 700, OTV_CYAN, 1.0f, 0, ALIGN_LEFT);

  const char *szRaw = store_get("sub_size", "100");
  int szPct = strcmp(szRaw, "85") == 0 ? 85 : strcmp(szRaw, "120") == 0 ? 120 : strcmp(szRaw, "140") == 0 ? 140 : 100;
  int fontPx = (int)(26.0f * (szPct / 100.0f) + 0.5f);

  const char *posRaw = store_get("sub_pos", "9");
  float bottomPad = strcmp(posRaw, "6") == 0 ? 22.0f : strcmp(posRaw, "14") == 0 ? 68.0f : 42.0f;

  const char *styRaw = store_get("sub_style", "white_outline");
  int useYellow = strcmp(styRaw, "yellow_outline") == 0;
  int useBox = strcmp(styRaw, "white_box") == 0;

  const char *sample = "This is how subtitles will appear during playback.";
  float sy = y + h - bottomPad - fontPx;
  if (useBox) {
    float tw = text_width(sample, fontPx, 600, 0) + 34.0f;
    gfx_rrect(x + (w - tw) * 0.5f, sy - 8.0f, tw, fontPx + 18.0f, 10.0f, RGBA(0, 0, 0, 185));
  }
  uint32_t fg = useYellow ? RGB(255, 230, 80) : RGB(255, 255, 255);
  text_draw(sample, x + w * 0.5f + 1.5f, sy + 1.5f, fontPx, 600, RGBA(0, 0, 0, 210), 0, w - 64.0f, ALIGN_CENTER);
  text_draw(sample, x + w * 0.5f, sy, fontPx, 600, fg, 0, w - 64.0f, ALIGN_CENTER);
}

static void settings_draw(void) {
  /* Clear cleanly below the horizontal top navigation bar with overscan-safe margins */
  text_draw("Settings", 56.0f, 104.0f, 36, 800, RGB(255, 255, 255), 0, 0, ALIGN_LEFT);
  const char *hint = inRight
    ? (catIdx == CAT_ACCOUNT ? "Arrows: Navigate   ·   OK: Edit / Action" : "Left / Back: Categories   ·   OK / Right: Change")
    : "Up: Nav Bar   ·   Down: Category   ·   Right / OK: Configure";
  text_draw(hint, 1864.0f, 118.0f, 16, 500, RGBA(148, 163, 184, 200), 0, 0, ALIGN_RIGHT);

  /* Left Category Rail */
  float lx = 56.0f, ly = 158.0f, lw = 360.0f, lh = 866.0f;
  draw_obsidian_card(lx, ly, lw, lh, 22.0f);
  for (int i = 0; i < CAT_COUNT; i++) {
    float cy = ly + 26.0f + i * 76.0f;
    int isAct = (catIdx == i);
    int isFoc = (!topNav.active && !inRight && catIdx == i);
    gfx_rrect(lx + 18.0f, cy, lw - 36.0f, 62.0f, 14.0f,
              isFoc ? RGBA(14, 38, 54, 245) : (isAct ? RGBA(0, 229, 255, 26) : RGBA(255, 255, 255, 0)));
    if (isFoc) gfx_focus_ring(lx + 18.0f, cy, lw - 36.0f, 62.0f, 14.0f, OTV_CYAN);
    if (isAct) gfx_rrect(lx + 10.0f, cy + 16.0f, 4.0f, 30.0f, 2.0f, OTV_CYAN);
    text_draw(CAT_NAMES[i], lx + 38.0f, cy + 18.0f, 20, isAct || isFoc ? 700 : 600,
              isFoc ? RGB(255, 255, 255) : (isAct ? OTV_CYAN : RGB(214, 222, 234)), 0, lw - 64.0f, ALIGN_LEFT);
  }

  /* Subtle version footer on category rail */
  char verFoot[64];
  snprintf(verFoot, sizeof verFoot, "OpenTV Beta %s", update_current_ver());
  text_draw(verFoot, lx + 28.0f, ly + lh - 46.0f, 15, 600, RGBA(148, 163, 184, 155), 0, lw - 56.0f, ALIGN_LEFT);

  /* Right Content Pane */
  float rx = 444.0f, ry = 158.0f, rw = 1420.0f, rh = 866.0f;
  draw_obsidian_card(rx, ry, rw, rh, 22.0f);
  text_draw(CAT_NAMES[catIdx], rx + 40.0f, ry + 28.0f, 30, 800, RGB(255, 255, 255), 0, 0, ALIGN_LEFT);
  text_draw(CAT_DESCS[catIdx], rx + 40.0f, ry + 68.0f, 17, 500, RGBA(148, 163, 184, 210), 0, rw - 80.0f, ALIGN_LEFT);

  float ix = rx + 40.0f;
  float iw = rw - 80.0f;
  float iy0 = ry + 116.0f;
  float step = 98.0f;

  if (catIdx == CAT_PLAYBACK) {
    const char *defPl = strcmp(store_get("default_player", "exo"), "vlc") == 0 ? "External (VLC)" : "Media3 + FFmpeg";
    const char *dtsRaw = store_get("dtsMode", "auto");
    const char *dtsVal = strcmp(dtsRaw, "convert") == 0 ? "Convert (PCM)" : (strcmp(dtsRaw, "off") == 0 ? "Off (Passthrough)" : "Auto (FFmpeg)");
    const char *bufRaw = store_get("live_buf", "balanced");
    const char *bufVal = strcmp(bufRaw, "low") == 0 ? "Low Latency" : (strcmp(bufRaw, "high") == 0 ? "High Stability" : "Balanced");
    int autoNext = strcmp(store_get("autoplay_next", "on"), "on") == 0;
    int autoRec  = strcmp(store_get("auto_recover", "on"), "on") == 0;

    draw_setting_row(ix, iy0 + 0 * step, iw, "Default VOD Player", "Choose built-in Media3 player or hand off to external VLC / MX.", 0, 0, defPl, !topNav.active && inRight && rowIdx == 0);
    draw_setting_row(ix, iy0 + 1 * step, iw, "Audio / DTS Mode", "Auto uses device decoders first, Convert forces PCM, Off passes through.", 0, 0, dtsVal, !topNav.active && inRight && rowIdx == 1);
    draw_setting_row(ix, iy0 + 2 * step, iw, "Live TV Buffer", "Lower latency zaps faster; High stability helps on unstable Wi-Fi.", 0, 0, bufVal, !topNav.active && inRight && rowIdx == 2);
    draw_setting_row(ix, iy0 + 3 * step, iw, "Auto-Play Next Episode", "Show countdown and launch the next episode automatically.", 1, autoNext, NULL, !topNav.active && inRight && rowIdx == 3);
    draw_setting_row(ix, iy0 + 4 * step, iw, "Playback Recovery", "Automatically reconnect or fail over to backup streams on stall.", 1, autoRec, NULL, !topNav.active && inRight && rowIdx == 4);
  } else if (catIdx == CAT_SUBTITLES) {
    const char *priCode = store_get(PREF_AUDIO_PRIMARY, PREF_AUDIO_PRIMARY_DEFAULT);
    const char *secCode = store_get(PREF_AUDIO_SECONDARY, PREF_AUDIO_SECONDARY_DEFAULT);
    const char *subCode = store_get(PREF_SUBTITLE_DEFAULT, PREF_SUBTITLE_DEFAULT_VAL);
    const char *priVal = lang_label(priCode);
    const char *secVal = strcmp(lang_iso2(secCode), "off") == 0 ? "None" : lang_label(secCode);
    const char *subDefVal = lang_label(subCode);

    char szVal[16];
    snprintf(szVal, sizeof szVal, "%s%%", store_get("sub_size", "100"));
    const char *posRaw = store_get("sub_pos", "9");
    const char *posVal = strcmp(posRaw, "6") == 0 ? "Low (6%)" : (strcmp(posRaw, "14") == 0 ? "High (14%)" : "Default (9%)");
    const char *styRaw = store_get("sub_style", "white_outline");
    const char *styVal = strcmp(styRaw, "yellow_outline") == 0 ? "Yellow / Outline" : (strcmp(styRaw, "white_box") == 0 ? "White / Soft Box" : "White / Outline");

    float subStep = 82.0f;
    float subH = 72.0f;
    draw_setting_row_h(ix, iy0 + 0 * subStep, iw, subH, "Primary Audio Language", "Preferred audio track & stream ranking language.", 0, 0, priVal, !topNav.active && inRight && rowIdx == 0);
    draw_setting_row_h(ix, iy0 + 1 * subStep, iw, subH, "Secondary Audio Language", "Fallback audio language when primary is unavailable.", 0, 0, secVal, !topNav.active && inRight && rowIdx == 1);
    draw_setting_row_h(ix, iy0 + 2 * subStep, iw, subH, "Default Subtitles", "Automatically select this subtitle language on playback start.", 0, 0, subDefVal, !topNav.active && inRight && rowIdx == 2);
    draw_setting_row_h(ix, iy0 + 3 * subStep, iw, subH, "Subtitle Size", "Scale caption text size for comfortable 10-foot viewing.", 0, 0, szVal, !topNav.active && inRight && rowIdx == 3);
    draw_setting_row_h(ix, iy0 + 4 * subStep, iw, subH, "Subtitle Position", "Adjust vertical height of captions above the bottom edge.", 0, 0, posVal, !topNav.active && inRight && rowIdx == 4);
    draw_setting_row_h(ix, iy0 + 5 * subStep, iw, subH, "Subtitle Style", "Select text color and backdrop treatment for readability.", 0, 0, styVal, !topNav.active && inRight && rowIdx == 5);

    draw_sub_preview(ix, iy0 + 6 * subStep + 14.0f, iw, 214.0f);
  } else if (catIdx == CAT_DISPLAY) {
    int heroOn  = strcmp(store_get("hero_banner", "on"), "on") == 0;
    int rateOn  = strcmp(store_get("poster_badges", "off"), "on") == 0;
    int qualOn  = strcmp(store_get("quality_badges", "on"), "on") == 0;
    int animOn  = strcmp(store_get("smooth_anim", "on"), "on") == 0;

    draw_setting_row(ix, iy0 + 0 * step, iw, "Hero Banner", "Show cinematic featured banner at the top of the Home screen.", 1, heroOn, NULL, !topNav.active && inRight && rowIdx == 0);
    draw_setting_row(ix, iy0 + 1 * step, iw, "Poster Rating Badges", "Overlay cached TMDB scores on movie and series posters.", 1, rateOn, NULL, !topNav.active && inRight && rowIdx == 1);
    draw_setting_row(ix, iy0 + 2 * step, iw, "Quality Badges", "Display DV, 4K, HDR, and FHD tags on posters in browse grids.", 1, qualOn, NULL, !topNav.active && inRight && rowIdx == 2);
    draw_setting_row(ix, iy0 + 3 * step, iw, "Smooth Animations", "Enable GPU-composited card zoom and focus transition glides.", 1, animOn, NULL, !topNav.active && inRight && rowIdx == 3);
  } else if (catIdx == CAT_SOURCES) {
    const char *am = store_get("live_aspect", "auto");
    const char *amVal = strcmp(am, "fill") == 0 ? "16:9 Fill" : (strcmp(am, "zoom") == 0 ? "Zoom" : "Auto (PAR)");
    int qualOn = strcmp(store_get("quality_badges", "on"), "on") == 0;
    int preOn  = strcmp(store_get("preload_search", "on"), "on") == 0;
    rebuild_cat_mgr();
    int total = 3 + cmCount;
    int vis = 7;
    if (srcScroll > total - vis) srcScroll = total > vis ? total - vis : 0;
    if (srcScroll < 0) srcScroll = 0;
    for (int v = 0; v < vis; v++) {
      int r = srcScroll + v;
      if (r >= total) break;
      float ry2 = iy0 + v * 96.0f;
      int foc = (!topNav.active && inRight && rowIdx == r);
      if (r == 0) draw_setting_row(ix, ry2, iw, "Default Live Aspect", "Aspect scaling mode applied when opening Live TV channels.", 0, 0, amVal, foc);
      else if (r == 1) draw_setting_row(ix, ry2, iw, "Show 4K / HDR Badges", "Detect and show resolution / dynamic-range tags on streams.", 1, qualOn, NULL, foc);
      else if (r == 2) draw_setting_row(ix, ry2, iw, "Preload Search Pool", "Warm catalog index in the background for instant search results.", 1, preOn, NULL, foc);
      else {
        const CatMgrRow *mr = &cmRows[r - 3];
        if (mr->isMaster) {
          const StremioAddon *ad = stremio_addon_get(mr->addonIdx);
          if (!ad) continue;
          char lbl[128], desc[128];
          snprintf(lbl, sizeof lbl, "%s  (All Catalogs)", ad->name[0] ? ad->name : ad->id);
          snprintf(desc, sizeof desc, "Master toggle for all %d catalog rows from this addon.", stremio_addon_cat_count(mr->addonIdx));
          draw_setting_row(ix, ry2, iw, lbl, desc, 1, stremio_addon_any_cat_enabled(mr->addonIdx), NULL, foc);
        } else {
          const StremioCatalog *sc = stremio_catalog_get(mr->catIdx);
          if (!sc) continue;
          char lbl[128], desc[128];
          snprintf(lbl, sizeof lbl, "   ·  %s", sc->name);
          snprintf(desc, sizeof desc, "%s  ·  %s", sc->addonName, sc->type);
          draw_setting_row(ix, ry2, iw, lbl, desc, 1, sc->enabled, NULL, foc);
        }
      }
    }
    if (cmCount == 0) {
      text_draw("Built-in TMDB & Malayalam rows are always on. Sync Stremio addons in Account & Sync to manage addon catalogs.",
                ix, iy0 + 3 * 96.0f + 16.0f, 16, 500, RGBA(148, 163, 184, 195), 0, iw, ALIGN_LEFT);
    }
  } else if (catIdx == CAT_ACCOUNT) {
    text_draw("IPTV (XTREAM CODES)", ix, iy0 - 8.0f, 14, 700, OTV_CYAN, 1.0f, 0, ALIGN_LEFT);
    draw_account_field(ix, iy0 + 16.0f, iw, "Server URL", cfg.serverUrl, 0, !topNav.active && inRight && rowIdx == 0, !editingStremio && editingField == 0);
    draw_account_field(ix, iy0 + 96.0f, iw * 0.49f, "Username", cfg.username, 0, !topNav.active && inRight && rowIdx == 1, !editingStremio && editingField == 1);
    draw_account_field(ix + iw * 0.51f, iy0 + 96.0f, iw * 0.49f, "Password", cfg.password, 1, !topNav.active && inRight && rowIdx == 2, !editingStremio && editingField == 2);

    float by = iy0 + 178.0f;
    int focConn = (!topNav.active && inRight && rowIdx == 3);
    int focDisc = (!topNav.active && inRight && rowIdx == 4);
    gfx_rrect(ix, by, 230.0f, 48.0f, 12.0f, focConn ? OTV_CYAN : RGBA(0, 229, 255, 42));
    if (focConn) gfx_focus_ring(ix, by, 230.0f, 48.0f, 12.0f, OTV_CYAN);
    text_draw(connecting ? "Connecting..." : "Save & Connect", ix + 115.0f, by + 13.0f, 18, 700,
              focConn ? RGB(8, 12, 20) : RGB(255, 255, 255), 0, 0, ALIGN_CENTER);

    gfx_rrect(ix + 246.0f, by, 180.0f, 48.0f, 12.0f, focDisc ? RGB(239, 68, 68) : RGBA(239, 68, 68, 48));
    if (focDisc) gfx_focus_ring(ix + 246.0f, by, 180.0f, 48.0f, 12.0f, RGB(239, 68, 68));
    text_draw("Disconnect", ix + 336.0f, by + 13.0f, 18, 700, RGB(255, 255, 255), 0, 0, ALIGN_CENTER);

    if (statusMsg[0]) {
      text_draw(statusMsg, ix + 450.0f, by + 14.0f, 16, 600, RGB(226, 232, 240), 0, iw - 454.0f, ALIGN_LEFT);
    }

    float sy = by + 72.0f;
    text_draw("STREMIO ACCOUNT & ADDON SYNC", ix, sy, 14, 700, OTV_CYAN, 1.0f, 0, ALIGN_LEFT);
    if (stremio_auth_expired()) {
      const char *expMsg = "Session expired \xe2\x80\x94 please sign in again";
      float ew = text_width(expMsg, 14, 700, 0) + 28.0f;
      float ex = ix + iw - ew;
      gfx_rrect(ex, sy - 6.0f, ew, 26.0f, 8.0f, RGBA(245, 158, 11, 46));
      gfx_ring(ex, sy - 6.0f, ew, 26.0f, 8.0f, 1.2f, RGB(245, 158, 11));
      text_draw(expMsg, ex + ew * 0.5f, sy - 1.0f, 14, 700, RGB(251, 191, 36), 0, 0, ALIGN_CENTER);
    }
    draw_account_field(ix, sy + 24.0f, iw * 0.49f, "Stremio Email", stEmail, 0, !topNav.active && inRight && rowIdx == 5, editingStremio && editingField == 0);
    draw_account_field(ix + iw * 0.51f, sy + 24.0f, iw * 0.49f, "Stremio Password", stPass, 1, !topNav.active && inRight && rowIdx == 6, editingStremio && editingField == 1);
    draw_account_field(ix, sy + 104.0f, iw, "Stremio AuthKey (optional manual paste)", stKey, 1, !topNav.active && inRight && rowIdx == 7, editingStremio && editingField == 2);

    float sby = sy + 186.0f;
    int fStIn = (!topNav.active && inRight && rowIdx == 8);
    int fStSy = (!topNav.active && inRight && rowIdx == 9);
    int fStLo = (!topNav.active && inRight && rowIdx == 10);
    gfx_rrect(ix, sby, 200.0f, 48.0f, 12.0f, fStIn ? OTV_CYAN : RGBA(0, 229, 255, 42));
    if (fStIn) gfx_focus_ring(ix, sby, 200.0f, 48.0f, 12.0f, OTV_CYAN);
    text_draw(stBusy ? "Working..." : "Sign In", ix + 100.0f, sby + 13.0f, 18, 700,
              fStIn ? RGB(8, 12, 20) : RGB(255, 255, 255), 0, 0, ALIGN_CENTER);

    gfx_rrect(ix + 216.0f, sby, 210.0f, 48.0f, 12.0f, fStSy ? OTV_CYAN : RGBA(56, 189, 248, 38));
    if (fStSy) gfx_focus_ring(ix + 216.0f, sby, 210.0f, 48.0f, 12.0f, OTV_CYAN);
    text_draw("Sync Addons", ix + 321.0f, sby + 13.0f, 18, 700,
              fStSy ? RGB(8, 12, 20) : RGB(255, 255, 255), 0, 0, ALIGN_CENTER);

    gfx_rrect(ix + 442.0f, sby, 160.0f, 48.0f, 12.0f, fStLo ? RGB(239, 68, 68) : RGBA(239, 68, 68, 48));
    if (fStLo) gfx_focus_ring(ix + 442.0f, sby, 160.0f, 48.0f, 12.0f, RGB(239, 68, 68));
    text_draw("Sign Out", ix + 522.0f, sby + 13.0f, 18, 700, RGB(255, 255, 255), 0, 0, ALIGN_CENTER);

    text_draw(stremio_status_msg(), ix + 622.0f, sby + 14.0f, 16, 600,
              stremio_auth_expired() ? RGB(251, 191, 36) : OTV_CYAN, 0, iw - 626.0f, ALIGN_LEFT);

    if (qrUrl[0]) {
      float qy = sby + 72.0f;
      qr_draw(qrUrl, ix, qy, 148.0f, 12.0f, 10.0f);
      text_draw("Phone Companion", ix + 174.0f, qy + 20.0f, 20, 700, RGB(255, 255, 255), 0, 0, ALIGN_LEFT);
      text_draw("Scan this QR code to type URLs or credentials from your phone.",
                ix + 174.0f, qy + 54.0f, 16, 500, RGBA(148, 163, 184, 220), 0, iw - 190.0f, ALIGN_LEFT);
      text_draw(qrUrl, ix + 174.0f, qy + 90.0f, 16, 600, OTV_CYAN, 0, iw - 190.0f, ALIGN_LEFT);
    }
  } else if (catIdx == CAT_STORAGE) {
    char cachePill[32], verPill[64], updPill[128], memPill[64];
    snprintf(cachePill, sizeof cachePill, "Clear (%d MB)", img_used_mb());
    snprintf(verPill, sizeof verPill, "v%s (%d)", update_current_ver(), update_current_code());

    const char *updMsg = update_status_msg();
    if (update_state() == UPD_AVAIL) snprintf(updPill, sizeof updPill, "Install v%s", update_avail_ver());
    else if (updMsg && *updMsg) snprintf(updPill, sizeof updPill, "%s", updMsg);
    else snprintf(updPill, sizeof updPill, "Check for Updates");

    int totMb = plat_mem_total_mb();
    if (totMb > 0) snprintf(memPill, sizeof memPill, "%d MB RAM", totMb);
    else snprintf(memPill, sizeof memPill, "Budget %d MB", img_budget_mb());

    draw_setting_row(ix, iy0 + 0 * step, iw, "Clear Image Cache", "Immediately release cached poster and backdrop textures from GPU memory.", 0, 0, cachePill, !topNav.active && inRight && rowIdx == 0);
    draw_setting_row(ix, iy0 + 1 * step, iw, "App Version", "OpenTV Beta build currently installed on this device.", 0, 0, verPill, !topNav.active && inRight && rowIdx == 1);
    draw_setting_row(ix, iy0 + 2 * step, iw, "Software Update", "Check for the latest OpenTV Beta release or install a downloaded update.", 0, 0, updPill, !topNav.active && inRight && rowIdx == 2);
    draw_setting_row(ix, iy0 + 3 * step, iw, "Device Memory", "Detected system RAM and active image cache budget.", 0, 0, memPill, !topNav.active && inRight && rowIdx == 3);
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
