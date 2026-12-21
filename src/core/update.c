#include "core/update.h"
#include "core/app.h"
#include "core/net.h"
#include "core/store.h"
#include "core/json.h"
#include "platform/plat.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define OTV_STR_(x) #x
#define OTV_STR(x) OTV_STR_(x)
#ifdef OTV_BETA
#undef OTV_VER_CODE
#define OTV_VER_CODE OTV_BETA_CODE
#define OTV_VER_STR OTV_STR(OTV_BETA_NAME)
#elif defined(OTV_VER_NAME)
#define OTV_VER_STR OTV_STR(OTV_VER_NAME)
#else
#define OTV_VER_STR "3.0.8"
#endif
#ifndef OTV_VER_CODE
#define OTV_VER_CODE 108
#endif

#define URL_BETA   "https://raw.githubusercontent.com/onetwoflick/OpenTV/v3-native/version-v3.json"
#define URL_STABLE "https://raw.githubusercontent.com/onetwoflick/OpenTV/main/version.json"

static struct {
  UpdState st;
  char availVer[32];
  int availCode;
  char apkUrl[512];
  char sha256[72];
  char notes[1024];
  char msg[256];
  int pct;
  unsigned long job;
} U;

void update_init(void) {
  memset(&U, 0, sizeof U);
  U.st = UPD_IDLE;
}

const char *update_channel(void) {
  const char *c = store_get("updChannel", "beta");
  return (!strcmp(c, "stable")) ? "stable" : "beta";
}

void update_set_channel(const char *ch) {
  if (ch && !strcmp(ch, "stable")) store_set("updChannel", "stable");
  else store_set("updChannel", "beta");
}

const char *update_current_ver(void) { return OTV_VER_STR; }
const char *update_current(void) { return OTV_VER_STR; }
int update_current_code(void) { return OTV_VER_CODE; }
UpdState update_state(void) { return U.st; }
const char *update_avail_ver(void) { return U.availVer; }
const char *update_avail_notes(void) { return U.notes; }
const char *update_status_msg(void) { return U.msg; }
int update_progress_pct(void) { return U.pct; }

static void on_check_reply(int st, const unsigned char *body, size_t len, void *ud) {
  (void)len;
  int manual = (int)(size_t)ud;
  if (st < 200 || st >= 300 || !body) {
    U.st = UPD_ERROR;
    snprintf(U.msg, sizeof U.msg, "Could not reach GitHub");
    if (manual) toast("Could not check for updates", 3000, NULL);
    return;
  }

  cJSON *j = net_json(body);
  if (!j) {
    U.st = UPD_ERROR;
    if (manual) toast("Invalid update manifest", 3000, NULL);
    return;
  }

  int rCode = js_int(j, "versionCode", 0);
  const char *rVer = js_str(j, "versionName", "");
  const char *rUrl = js_str(j, "apkUrl", "");
  const char *rSha = js_str(j, "sha256", "");
  const char *rNotes = js_str(j, "releaseNotes", "");

  if (rCode > OTV_VER_CODE && *rUrl) {
    U.st = UPD_AVAIL;
    U.availCode = rCode;
    snprintf(U.availVer, sizeof U.availVer, "%s", rVer);
    snprintf(U.apkUrl, sizeof U.apkUrl, "%s", rUrl);
    snprintf(U.sha256, sizeof U.sha256, "%s", rSha);
    snprintf(U.notes, sizeof U.notes, "%s", rNotes);
    snprintf(U.msg, sizeof U.msg, "OpenTV v%s is ready to install", rVer);
    toast(U.msg, 4500, "UPDATE");
  } else {
    U.st = UPD_NONE;
    snprintf(U.msg, sizeof U.msg, "You are on the latest version (v%s)", OTV_VER_STR);
    if (manual) toast(U.msg, 3000, NULL);
  }
  net_json_free(j);
}

void update_check(int manual) {
#ifdef OTV_BETA
  // Local previews must never offer a production APK.
  if (manual) toast("Local Beta - online updates disabled", 3000, "UPDATE");
  return;
#endif
  if (U.st == UPD_CHECKING || U.st == UPD_DOWNLOADING) {
    if (manual && U.msg[0]) toast(U.msg, 2500, "UPDATE");
    return;
  }
  U.st = UPD_CHECKING;
  snprintf(U.msg, sizeof U.msg, "Checking GitHub for updates...");
  if (manual) toast(U.msg, 2000, NULL);
  const char *base = !strcmp(update_channel(), "stable") ? URL_STABLE : URL_BETA;
  char url[640];
  snprintf(url, sizeof url, "%s?t=%lld", base, (long long)time(NULL));
  net_get_timeout(url, 12000, on_check_reply, (void *)(size_t)manual);
}

static void on_install_event(const char *payload, void *ud) {
  (void)ud;
  if (!payload || !*payload) return;
  cJSON *j = cJSON_Parse(payload);
  if (!j) return;
  if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(j, "finished"))) {
    U.st = UPD_IDLE;
    U.job = 0;
    toast("Update installed!", 3000, "OK");
  } else if (cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(j, "returnValue"))) {
    U.st = UPD_ERROR;
    U.job = 0;
    snprintf(U.msg, sizeof U.msg, "%s", js_str(j, "errorText", "Update failed"));
    toast(U.msg, 4000, "ERROR");
  } else {
    const char *st = js_str(j, "statusText", "");
    int p = js_int(j, "progress", -1);
    if (p >= 0) U.pct = p;
    if (*st) snprintf(U.msg, sizeof U.msg, "%s", st);
  }
  cJSON_Delete(j);
}

void update_start_install(void) {
  if (U.st != UPD_AVAIL || !U.apkUrl[0]) return;
  if (!U.sha256[0]) {
    /* Fallback to external browser download if sha256 isn't set in manifest */
    plat_play_external(U.apkUrl, "OpenTV Update");
    return;
  }
  U.st = UPD_DOWNLOADING;
  U.pct = 0;
  snprintf(U.msg, sizeof U.msg, "Downloading OpenTV v%s...", U.availVer);
  toast(U.msg, 2500, "UPDATE");
  char dlUrl[640];
  snprintf(dlUrl, sizeof dlUrl, "%s%st=%lld", U.apkUrl, strchr(U.apkUrl, '?') ? "&" : "?", (long long)time(NULL));
  cJSON *req = cJSON_CreateObject();
  cJSON_AddStringToObject(req, "ipkUrl", dlUrl);
  cJSON_AddStringToObject(req, "ipkHash", U.sha256);
  char *json = cJSON_PrintUnformatted(req);
  cJSON_Delete(req);
  if (json) {
    U.job = plat_luna_subscribe("/install", json, on_install_event, NULL);
    free(json);
  }
}

void update_cancel(void) {
  if (U.job) {
    plat_luna_cancel(U.job);
    U.job = 0;
  }
  U.st = UPD_IDLE;
}

void update_dismiss(void) {
  if (U.st == UPD_AVAIL) U.st = UPD_IDLE;
}
