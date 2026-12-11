#include "core/m3u.h"
#include "core/net.h"
#include "core/json.h"
#include "ui/gfx.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static const FreeFeedDef FEEDS[] = {
  { "mal", "Malayalam", "\xe0\xb4\xae\xe0\xb4\xb2\xe0\xb4\xaf\xe0\xb4\xbe\xe0\xb4\xb3\xe0\xb4\x82", "MALAYALAM", "https://iptv-org.github.io/iptv/languages/mal.m3u", RGB(229, 57, 53), RGB(183, 28, 28), 0 },
  { "hin", "Hindi", "\xe0\xa4\xb9\xe0\xa4\xbf\xe0\xa4\xa8\xe0\xa5\x8d\xe0\xa4\xa6\xe0\xa5\x80", "HINDI", "https://iptv-org.github.io/iptv/languages/hin.m3u", RGB(142, 36, 170), RGB(74, 20, 140), 0 },
  { "tam", "Tamil", "\xe0\xae\xa4\xe0\xae\xae\xe0\xae\xbf\xe0\xae\xb4\xe0\xaf\x8d", "TAMIL", "https://iptv-org.github.io/iptv/languages/tam.m3u", RGB(0, 137, 123), RGB(0, 77, 64), 0 },
  { "us-sports", "American Sports", "NFL \xc2\xb7 NBA \xc2\xb7 ESPN", "US SPORTS", "https://iptv-org.github.io/iptv/categories/sports.m3u", RGB(13, 71, 161), RGB(183, 28, 28), 1 },
  { "sports", "Sports", "LIVE", "SPORTS", "https://iptv-org.github.io/iptv/categories/sports.m3u", RGB(46, 125, 50), RGB(27, 94, 32), 0 },
  { "news", "Global News", "24/7", "NEWS", "https://iptv-org.github.io/iptv/categories/news.m3u", RGB(198, 40, 40), RGB(127, 0, 0), 0 },
  { "movies", "Movies", "CINEMA", "MOVIES", "https://iptv-org.github.io/iptv/categories/movies.m3u", RGB(81, 45, 168), RGB(49, 27, 146), 0 }
};

int m3u_feed_count(void) { return (int)(sizeof(FEEDS) / sizeof(FEEDS[0])); }
const FreeFeedDef *m3u_feed_get(int idx) {
  if (idx < 0 || idx >= m3u_feed_count()) return &FEEDS[0];
  return &FEEDS[idx];
}

static void extract_attr(const char *line, const char *key, char *out, size_t cap) {
  out[0] = 0;
  char pat[64];
  snprintf(pat, sizeof pat, "%s=\"", key);
  const char *p = strstr(line, pat);
  if (!p) return;
  p += strlen(pat);
  const char *e = strchr(p, '"');
  if (!e) return;
  size_t n = (size_t)(e - p);
  if (n >= cap) n = cap - 1;
  memcpy(out, p, n);
  out[n] = 0;
}

static int ci_contains(const char *hay, const char *needle) {
  if (!hay || !needle || !*needle) return 0;
  size_t nl = strlen(needle);
  for (const char *p = hay; *p; p++) {
    if (strncasecmp(p, needle, nl) == 0) return 1;
  }
  return 0;
}

static int is_us_sports(const OtvItem *it) {
  if (!strcmp(it->country, "us")) return 1;
  static const char *const KW[] = {
    "nfl", "nba", "mlb", "nhl", "mls", "ncaa", "espn", "fox sports", "cbs sports",
    "nbc sports", "acc network", "sec network", "big ten", "bally sports", "ufc",
    "wwe", "aew", "nascar", "pga", "united states", "(us)", "[us]", NULL
  };
  for (int i = 0; KW[i]; i++) {
    if (ci_contains(it->title, KW[i])) return 1;
  }
  return 0;
}

static void classify_cat(const char *rawCat, char *out, size_t cap) {
  if (!rawCat || !*rawCat) { snprintf(out, cap, "General"); return; }
  if (ci_contains(rawCat, "news") || ci_contains(rawCat, "business") || ci_contains(rawCat, "weather")) snprintf(out, cap, "News");
  else if (ci_contains(rawCat, "movie") || ci_contains(rawCat, "cinema") || ci_contains(rawCat, "series")) snprintf(out, cap, "Movies & Series");
  else if (ci_contains(rawCat, "kid") || ci_contains(rawCat, "animat") || ci_contains(rawCat, "cartoon")) snprintf(out, cap, "Kids & Animation");
  else if (ci_contains(rawCat, "sport")) snprintf(out, cap, "Sports");
  else if (ci_contains(rawCat, "music")) snprintf(out, cap, "Music");
  else if (ci_contains(rawCat, "relig") || ci_contains(rawCat, "spirit")) snprintf(out, cap, "Devotional");
  else if (ci_contains(rawCat, "entertain") || ci_contains(rawCat, "comedy")) snprintf(out, cap, "Entertainment");
  else if (ci_contains(rawCat, "docu") || ci_contains(rawCat, "educat") || ci_contains(rawCat, "science")) snprintf(out, cap, "Documentary & Learning");
  else if (ci_contains(rawCat, "cultur") || ci_contains(rawCat, "travel") || ci_contains(rawCat, "lifestyle")) snprintf(out, cap, "Lifestyle & Culture");
  else snprintf(out, cap, "%s", rawCat);
}

typedef struct {
  const FreeFeedDef *feed;
  XtreamListCb cb;
  void *ud;
} M3uReq;

static void on_m3u(int st, const unsigned char *body, size_t len, void *ud) {
  (void)len;
  M3uReq *r = ud;
  if (st < 200 || st >= 300 || !body) {
    if (r->cb) r->cb(0, "Could not load Free Web feed", NULL, r->ud);
    free(r);
    return;
  }

  OtvItemList list;
  memset(&list, 0, sizeof list);
  OtvItem cur;
  int hasCur = 0;

  const char *p = (const char *)body;
  while (*p) {
    const char *nl = strchr(p, '\n');
    size_t ll = nl ? (size_t)(nl - p) : strlen(p);
    if (ll > 0 && p[ll - 1] == '\r') ll--;

    char line[2048];
    if (ll >= sizeof line) ll = sizeof line - 1;
    memcpy(line, p, ll);
    line[ll] = 0;
    p = nl ? nl + 1 : p + strlen(p);

    if (!strncmp(line, "#EXTINF:", 8)) {
      memset(&cur, 0, sizeof cur);
      char grp[128] = "";
      extract_attr(line, "tvg-logo", cur.logo, sizeof cur.logo);
      extract_attr(line, "group-title", grp, sizeof grp);
      extract_attr(line, "tvg-id", cur.tvgId, sizeof cur.tvgId);
      extract_attr(line, "tvg-country", cur.country, sizeof cur.country);

      const char *comma = strrchr(line, ',');
      const char *title = comma ? comma + 1 : "Live Channel";
      while (*title == ' ') title++;

      if (xtream_is_dummy_header(title) || xtream_is_gold_tv(title)) {
        hasCur = 0;
        continue;
      }

      snprintf(cur.rawTitle, sizeof cur.rawTitle, "%s", title);
      snprintf(cur.title, sizeof cur.title, "%s", title);
      char *semi = strchr(grp, ';');
      if (semi) *semi = 0;
      classify_cat(grp, cur.category, sizeof cur.category);

      if (cur.tvgId[0]) {
        snprintf(cur.baseId, sizeof cur.baseId, "%s", cur.tvgId);
        char *at = strchr(cur.baseId, '@');
        if (at) *at = 0;
      }
      hasCur = 1;
    } else if (line[0] && line[0] != '#' && hasCur) {
      snprintf(cur.streamUrl, sizeof cur.streamUrl, "%s", line);
      snprintf(cur.streams[0].url, sizeof cur.streams[0].url, "%s", line);
      snprintf(cur.streams[0].quality, sizeof cur.streams[0].quality, "Default (m3u)");
      snprintf(cur.streams[0].feed, sizeof cur.streams[0].feed, "Primary");
      cur.nstreams = 1;
      hasCur = 0;

      if (r->feed && r->feed->usSportsFilter && !is_us_sports(&cur)) {
        continue;
      }

      if (list.count >= list.cap) {
        int ncap = list.cap ? list.cap * 2 : 128;
        OtvItem *ni = realloc(list.items, (size_t)ncap * sizeof(OtvItem));
        if (!ni) break;
        list.items = ni;
        list.cap = ncap;
      }
      list.items[list.count++] = cur;
    }
  }

  if (r->cb) r->cb(1, NULL, &list, r->ud);
  else otv_itemlist_free(&list);
  free(r);
}

void m3u_fetch_feed(const FreeFeedDef *feed, XtreamListCb cb, void *ud) {
  if (!feed || !feed->url) {
    if (cb) cb(0, "Invalid feed", NULL, ud);
    return;
  }
  M3uReq *r = calloc(1, sizeof *r);
  r->feed = feed; r->cb = cb; r->ud = ud;
  net_get_timeout(feed->url, 15000, on_m3u, r);
}

void m3u_enrich_streams_async(OtvItemList *list, void (*doneCb)(void *ud), void *ud) {
  (void)list;
  if (doneCb) doneCb(ud);
}
