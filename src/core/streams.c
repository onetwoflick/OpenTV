#include "core/streams.h"
#include "core/lang.h"
#include "core/net.h"
#include "core/store.h"
#include "core/stremio.h"
#include "core/tmdb.h"
#include "cJSON.h"
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static unsigned g_streamGen = 0;
static char     g_lastNotice[256];

const char *streams_last_notice(void) {
  return g_lastNotice;
}

static void url_encode_seg(const char *src, char *out, size_t cap) {
  if (!out || cap == 0) return;
  out[0] = 0;
  if (!src) return;
  static const char hex[] = "0123456789ABCDEF";
  size_t j = 0;
  for (size_t i = 0; src[i] && j + 1 < cap; i++) {
    unsigned char c = (unsigned char)src[i];
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
        c == '-' || c == '_' || c == '.' || c == '~' || c == ':') {
      out[j++] = (char)c;
    } else if (j + 4 <= cap) {
      out[j++] = '%';
      out[j++] = hex[(c >> 4) & 0xF];
      out[j++] = hex[c & 0xF];
    } else {
      break;
    }
  }
  out[j] = 0;
}

static int has_ci(const char *hay, const char *needle) {
  if (!hay || !needle || !*needle) return 0;
  size_t nl = strlen(needle);
  for (const char *p = hay; *p; p++) {
    if (strncasecmp(p, needle, nl) == 0) return 1;
  }
  return 0;
}

static int has_word_ci(const char *hay, const char *word) {
  return otv_lang_has_word_ci(hay, word);
}

static int64_t parse_size_bytes(const char *txt) {
  if (!txt) return 0;
  for (const char *p = txt; *p; p++) {
    if (!isdigit((unsigned char)*p)) continue;
    char num[20];
    int k = 0;
    int dots = 0;
    while ((isdigit((unsigned char)p[k]) || (p[k] == '.' && dots == 0)) && k < 16) {
      if (p[k] == '.') dots++;
      num[k] = p[k];
      k++;
    }
    num[k] = 0;
    double val = strtod(num, NULL);
    if (val <= 0.0) continue;
    const char *u = p + k;
    while (*u == ' ') u++;
    if (strncasecmp(u, "TB", 2) == 0 || strncasecmp(u, "TiB", 3) == 0) {
      return (int64_t)(val * 1099511627776.0);
    }
    if (strncasecmp(u, "GB", 2) == 0 || strncasecmp(u, "GiB", 3) == 0) {
      return (int64_t)(val * 1073741824.0);
    }
    if (strncasecmp(u, "MB", 2) == 0 || strncasecmp(u, "MiB", 3) == 0) {
      return (int64_t)(val * 1048576.0);
    }
    if (strncasecmp(u, "KB", 2) == 0 || strncasecmp(u, "KiB", 3) == 0) {
      return (int64_t)(val * 1024.0);
    }
  }
  return 0;
}

static void parse_size_label(const char *txt, char *out, size_t cap) {
  if (!out || cap == 0) return;
  out[0] = 0;
  if (!txt) return;
  for (const char *p = txt; *p; p++) {
    if (!isdigit((unsigned char)*p)) continue;
    char num[16];
    int k = 0;
    int dots = 0;
    while ((isdigit((unsigned char)p[k]) || (p[k] == '.' && dots == 0)) && k < 12) {
      if (p[k] == '.') dots++;
      num[k] = p[k];
      k++;
    }
    num[k] = 0;
    const char *u = p + k;
    while (*u == ' ') u++;
    if (strncasecmp(u, "GB", 2) == 0 || strncasecmp(u, "GiB", 3) == 0) {
      snprintf(out, cap, "%s GB", num);
      return;
    }
    if (strncasecmp(u, "MB", 2) == 0 || strncasecmp(u, "MiB", 3) == 0) {
      snprintf(out, cap, "%s MB", num);
      return;
    }
  }
}

static void format_video_size(double bytes, char *out, size_t cap) {
  if (bytes <= 0.0 || !out || cap == 0) return;
  const double gb = 1073741824.0;
  const double mb = 1048576.0;
  if (bytes >= gb) snprintf(out, cap, "%.1f GB", bytes / gb);
  else if (bytes >= mb) snprintf(out, cap, "%d MB", (int)(bytes / mb + 0.5));
}

static void classify_stream(StreamCandidate *sc, const char *metaText, const char *url) {
  /* Resolution */
  if (has_ci(metaText, "2160p") || has_word_ci(metaText, "4k") || has_word_ci(metaText, "uhd")) {
    snprintf(sc->resBadge, sizeof sc->resBadge, "4K");
  } else if (has_ci(metaText, "1080p") || has_word_ci(metaText, "fhd")) {
    snprintf(sc->resBadge, sizeof sc->resBadge, "1080p");
  } else if (has_ci(metaText, "720p")) {
    snprintf(sc->resBadge, sizeof sc->resBadge, "720p");
  } else if (has_ci(metaText, "480p") || has_word_ci(metaText, "sd")) {
    snprintf(sc->resBadge, sizeof sc->resBadge, "SD");
  }

  /* HDR / DV */
  if (has_ci(metaText, "dolby vision") || has_ci(metaText, "dovi") || has_word_ci(metaText, "dv")) {
    snprintf(sc->hdrBadge, sizeof sc->hdrBadge, "DV");
  } else if (has_ci(metaText, "hdr10+")) {
    snprintf(sc->hdrBadge, sizeof sc->hdrBadge, "HDR10+");
  } else if (has_ci(metaText, "hdr")) {
    snprintf(sc->hdrBadge, sizeof sc->hdrBadge, "HDR");
  }

  /* Codec */
  if (has_ci(metaText, "hevc") || has_ci(metaText, "x265") || has_ci(metaText, "h265") || has_ci(metaText, "h.265")) {
    snprintf(sc->codecBadge, sizeof sc->codecBadge, "HEVC");
  } else if (has_word_ci(metaText, "av1")) {
    snprintf(sc->codecBadge, sizeof sc->codecBadge, "AV1");
  } else if (has_ci(metaText, "x264") || has_ci(metaText, "h264") || has_ci(metaText, "h.264")) {
    snprintf(sc->codecBadge, sizeof sc->codecBadge, "H264");
  }

  /* Audio */
  if (has_ci(metaText, "atmos")) snprintf(sc->audioBadge, sizeof sc->audioBadge, "ATMOS");
  else if (has_ci(metaText, "truehd")) snprintf(sc->audioBadge, sizeof sc->audioBadge, "TRUEHD");
  else if (has_word_ci(metaText, "dts")) snprintf(sc->audioBadge, sizeof sc->audioBadge, "DTS");
  else if (has_ci(metaText, "eac3") || has_ci(metaText, "ddp") || has_ci(metaText, "dd+")) snprintf(sc->audioBadge, sizeof sc->audioBadge, "DD+");
  else if (has_ci(metaText, "ac3") || has_ci(metaText, "dd5.1")) snprintf(sc->audioBadge, sizeof sc->audioBadge, "AC3");
  else if (has_word_ci(metaText, "aac")) snprintf(sc->audioBadge, sizeof sc->audioBadge, "AAC");

  if (!sc->sizeLabel[0]) {
    parse_size_label(metaText, sc->sizeLabel, sizeof sc->sizeLabel);
  }
  if (has_ci(url, ".m3u8") || has_ci(url, ".ts")) sc->isLive = 1;
}

static int score_bitrate_estimate(const StreamCandidate *c) {
  if (!c || c->isLive || c->videoSize <= 0) return 0;
  /* Approximate 2-hour movie runtime (7200s) for relative quality tiering. */
  const double gb = (double)c->videoSize / 1073741824.0;
  if (strcmp(c->resBadge, "4K") == 0) {
    if (gb < 4.0) return -30;                  /* starved 4K rip */
    if (gb >= 8.0 && gb <= 30.0) return 25;    /* sweet spot */
    if (gb <= 65.0) return 10;                 /* acceptable / remux */
    if (gb > 75.0) return -20;                 /* bloated */
    return 0;
  }
  if (strcmp(c->resBadge, "1080p") == 0) {
    if (gb < 1.0) return -25;                  /* starved 1080p rip */
    if (gb >= 2.5 && gb <= 15.0) return 25;    /* sweet spot */
    if (gb <= 25.0) return 10;                 /* high-bitrate / remux */
    if (gb > 30.0) return -20;                 /* bloated */
    return 0;
  }
  if (strcmp(c->resBadge, "720p") == 0) {
    if (gb < 0.5) return -20;
    if (gb >= 1.0 && gb <= 6.0) return 20;
    if (gb <= 10.0) return 8;
    if (gb > 12.0) return -15;
    return 0;
  }
  if (gb < 0.25) return -10;
  return 0;
}

int streams_score_candidate(const StreamCandidate *c, const char *primaryLang, const char *secondaryLang) {
  if (!c) return 0;
  int score = 0;

  char text[640];
  snprintf(text, sizeof text, "%s %s", c->title, c->filename);

  /* Resolution (balanced so Primary audio language clearly wins over higher-res non-primary) */
  if (strcmp(c->resBadge, "4K") == 0) score += 120;
  else if (strcmp(c->resBadge, "1080p") == 0) score += 95;
  else if (strcmp(c->resBadge, "720p") == 0) score += 60;
  else if (strcmp(c->resBadge, "SD") == 0) score += 25;

  /* HDR / Dolby Vision */
  if (strcmp(c->hdrBadge, "DV") == 0) score += 25;
  else if (strcmp(c->hdrBadge, "HDR10+") == 0) score += 20;
  else if (strcmp(c->hdrBadge, "HDR") == 0) score += 15;

  /* Codec */
  if (strcmp(c->codecBadge, "HEVC") == 0) score += 15;
  else if (strcmp(c->codecBadge, "AV1") == 0) score += 12;
  else if (strcmp(c->codecBadge, "H264") == 0) score += 8;

  /* Audio format */
  if (strcmp(c->audioBadge, "ATMOS") == 0) score += 15;
  else if (strcmp(c->audioBadge, "TRUEHD") == 0) score += 12;
  else if (strcmp(c->audioBadge, "DTS") == 0) score += 10;
  else if (strcmp(c->audioBadge, "DD+") == 0) score += 8;
  else if (strcmp(c->audioBadge, "AC3") == 0) score += 6;
  else if (strcmp(c->audioBadge, "AAC") == 0) score += 3;

  /* Debrid instant cache bonus */
  int isCached = (has_ci(text, "[rd+]") || has_ci(text, "[tb+]") || has_ci(text, "[ad+]") ||
                  has_ci(text, "rd\xe2\x9a\xa1") || has_ci(text, "tb\xe2\x9a\xa1") || has_ci(text, "ad\xe2\x9a\xa1") ||
                  has_ci(text, "\xe2\x9a\xa1") || has_ci(text, "instant"));
  int isUncached = (has_ci(text, "uncached") || has_ci(text, "not cached") ||
                    has_ci(text, "download only") || has_ci(text, "[rd download]") ||
                    has_ci(text, "[tb download]") || has_ci(text, "[ad download]") ||
                    has_word_ci(text, "p2p") || has_ci(text, "\xe2\x8f\xb3"));
  if (isCached && !isUncached) {
    score += 90;
  } else if (has_ci(text, "cached") && !isUncached) {
    score += 90;
  }

  /* Language preferences (Primary >> Secondary >> Multi/Dual) */
  int matchedPrimary = 0;
  if (primaryLang && *primaryLang && lang_match_text(text, primaryLang)) {
    score += 400;
    matchedPrimary = 1;
  }
  if (secondaryLang && *secondaryLang && !otv_lang_eq_ci(primaryLang, secondaryLang) &&
      lang_match_text(text, secondaryLang)) {
    score += matchedPrimary ? 20 : 150;
  }
  if (has_word_ci(text, "multi") || has_ci(text, "dual audio") || has_ci(text, "dual-audio") ||
      has_word_ci(text, "dual")) {
    score += 35;
  }

  /* Bitrate / size quality estimate */
  score += score_bitrate_estimate(c);

  /* Strong penalties for poor sources */
  if (has_word_ci(text, "cam") || has_ci(text, "camrip") || has_ci(text, "hdcam") || has_ci(text, "hd-cam")) {
    score -= 500;
  }
  if (has_ci(text, "telesync") || has_ci(text, "hdts") || has_ci(text, "hd-ts") ||
      has_ci(text, "telecine") || has_word_ci(text, "ts") || has_word_ci(text, "tc")) {
    score -= 450;
  }
  if (has_ci(text, "screener") || has_ci(text, "dvdscr") || has_ci(text, "hdscr") ||
      has_word_ci(text, "scr") || has_ci(text, "workprint") || has_word_ci(text, "r5") ||
      has_ci(text, "predvd") || has_ci(text, "pre-dvd")) {
    score -= 400;
  }
  if (isUncached) {
    score -= 300;
  }

  /* Hi10P (10-bit H.264) often fails hardware decoding on TVs */
  int isH264 = (strcmp(c->codecBadge, "H264") == 0 || has_ci(text, "h264") ||
                has_ci(text, "h.264") || has_ci(text, "x264") || has_ci(text, "avc"));
  if (has_ci(text, "hi10p") || has_word_ci(text, "hi10") ||
      (isH264 && (has_ci(text, "10bit") || has_ci(text, "10-bit")))) {
    score -= 250;
  }

  /* Unsupported / legacy codecs and containers */
  if (has_word_ci(text, "wmv") || has_word_ci(text, "rmvb") || has_word_ci(text, "flv") ||
      has_word_ci(text, "divx") || has_word_ci(text, "xvid") || has_ci(text, "mpeg2") ||
      has_word_ci(text, "mpg") || has_word_ci(text, "avi") || has_word_ci(text, "3gp") ||
      has_ci(text, "realvideo") || has_word_ci(text, "vp6")) {
    score -= 250;
  }

  /* Moderate penalty for notWebReady */
  if (c->notWebReady) {
    score -= 80;
  }

  return score;
}

static int is_addon_error_card(const char *text) {
  if (!text || !*text) return 0;
  if (has_ci(text, "not configured")) return 1;
  if (has_ci(text, "failed to decrypt")) return 1;
  if (has_ci(text, "invalid config")) return 1;
  if (has_ci(text, "invalid token")) return 1;
  if (has_ci(text, "invalid api")) return 1;
  if (has_ci(text, "please configure")) return 1;
  if (has_ci(text, "configure your")) return 1;
  if (has_ci(text, "configure addon")) return 1;
  if (has_ci(text, "authentication failed")) return 1;
  if (has_ci(text, "unauthorized")) return 1;
  if (has_ci(text, "check your settings")) return 1;
  if (has_ci(text, "streaming provider") &&
      (has_ci(text, "error") || has_ci(text, "invalid") || has_ci(text, "expired") || has_ci(text, "failed"))) {
    return 1;
  }
  if (has_ci(text, "expired") &&
      (has_ci(text, "token") || has_ci(text, "api") || has_ci(text, "key") || has_ci(text, "account") || has_ci(text, "subscription"))) {
    return 1;
  }
  return 0;
}

static void record_notice(const char *addonName, const char *msg) {
  if (g_lastNotice[0]) return;
  char clean[200];
  snprintf(clean, sizeof clean, "%s", msg ? msg : "");
  for (char *p = clean; *p; p++) {
    if (*p == '\n' || *p == '\r' || *p == '\t') *p = ' ';
  }
  if (addonName && *addonName && clean[0]) {
    snprintf(g_lastNotice, sizeof g_lastNotice, "%s: %s", addonName, clean);
  } else if (clean[0]) {
    snprintf(g_lastNotice, sizeof g_lastNotice, "%s", clean);
  }
}

static int cmp_stream_desc(const void *a, const void *b) {
  const StreamCandidate *sa = (const StreamCandidate *)a;
  const StreamCandidate *sb = (const StreamCandidate *)b;
  if (sb->score != sa->score) return sb->score - sa->score;
  return strcmp(sa->addonName, sb->addonName);
}

typedef struct {
  unsigned         gen;
  int              pending;
  int              isLiveType;
  int              p2pSkipped;
  int              extSkipped;
  StreamCandidate *list;
  int              count;
  int              cap;
  char             primaryLang[16];
  char             secondaryLang[16];
  StreamsDoneCb    cb;
  void            *ud;
} StreamsCtx;

typedef struct {
  StreamsCtx *shared;
  char        addonName[48];
} ReqCtx;

static int ctx_ensure_cap(StreamsCtx *ctx, int needed) {
  if (ctx->cap >= needed) return 1;
  int newCap = ctx->cap > 0 ? ctx->cap * 2 : 64;
  while (newCap < needed) newCap *= 2;
  StreamCandidate *grown = realloc(ctx->list, (size_t)newCap * sizeof(StreamCandidate));
  if (!grown) return 0;
  ctx->list = grown;
  ctx->cap = newCap;
  return 1;
}

static void ctx_free(StreamsCtx *ctx) {
  if (!ctx) return;
  free(ctx->list);
  free(ctx);
}

static void parse_behavior_hints(StreamCandidate *sc, const cJSON *el, const char *metaText) {
  const cJSON *bh = cJSON_GetObjectItem(el, "behaviorHints");
  if (cJSON_IsObject(bh)) {
    /* proxyHeaders.request */
    const cJSON *ph = cJSON_GetObjectItem(bh, "proxyHeaders");
    const cJSON *req = ph ? cJSON_GetObjectItem(ph, "request") : NULL;
    if (cJSON_IsObject(req)) {
      const cJSON *hdr = NULL;
      cJSON_ArrayForEach(hdr, req) {
        if (sc->nProxyHeaders >= OTV_PROXY_HEADER_MAX) break;
        if (!hdr->string || !*hdr->string) continue;
        if (!cJSON_IsString(hdr) || !hdr->valuestring) continue;
        OtvProxyHeader *dst = &sc->proxyHeaders[sc->nProxyHeaders++];
        snprintf(dst->key, sizeof dst->key, "%s", hdr->string);
        snprintf(dst->val, sizeof dst->val, "%s", hdr->valuestring);
      }
    }

    /* videoSize */
    const cJSON *vs = cJSON_GetObjectItem(bh, "videoSize");
    if (cJSON_IsNumber(vs) && vs->valuedouble > 0.0) {
      sc->videoSize = (int64_t)vs->valuedouble;
    }

    /* filename */
    const cJSON *fn = cJSON_GetObjectItem(bh, "filename");
    if (cJSON_IsString(fn) && *fn->valuestring) {
      snprintf(sc->filename, sizeof sc->filename, "%s", fn->valuestring);
    }

    /* notWebReady */
    const cJSON *nwr = cJSON_GetObjectItem(bh, "notWebReady");
    if (cJSON_IsTrue(nwr) || (cJSON_IsNumber(nwr) && nwr->valueint != 0)) {
      sc->notWebReady = 1;
    }

    /* bingeGroup */
    const cJSON *bg = cJSON_GetObjectItem(bh, "bingeGroup");
    if (cJSON_IsString(bg) && *bg->valuestring) {
      snprintf(sc->bingeGroup, sizeof sc->bingeGroup, "%s", bg->valuestring);
    }
  }

  /* Fallback: parse videoSize from title/meta text if missing */
  if (sc->videoSize <= 0) {
    sc->videoSize = parse_size_bytes(metaText);
  }
  if (!sc->sizeLabel[0] && sc->videoSize > 0) {
    format_video_size((double)sc->videoSize, sc->sizeLabel, sizeof sc->sizeLabel);
  }
}

static void parse_embedded_subtitles(StreamCandidate *sc, const cJSON *el) {
  const cJSON *subs = cJSON_GetObjectItem(el, "subtitles");
  if (!cJSON_IsArray(subs)) return;
  const cJSON *se;
  cJSON_ArrayForEach(se, subs) {
    if (sc->nsubs >= OTV_SUB_MAX) break;
    const cJSON *su = cJSON_GetObjectItem(se, "url");
    if (!cJSON_IsString(su) || !*su->valuestring) continue;
    if (strncasecmp(su->valuestring, "https://", 8) != 0 &&
        strncasecmp(su->valuestring, "http://", 7) != 0) {
      continue;
    }
    OtvSubtitle *dst = &sc->subs[sc->nsubs++];
    memset(dst, 0, sizeof *dst);
    const cJSON *sid = cJSON_GetObjectItem(se, "id");
    const cJSON *slang = cJSON_GetObjectItem(se, "lang");
    const cJSON *slabel = cJSON_GetObjectItem(se, "label");
    if (cJSON_IsString(sid)) snprintf(dst->id, sizeof dst->id, "%s", sid->valuestring);
    snprintf(dst->url, sizeof dst->url, "%s", su->valuestring);
    if (cJSON_IsString(slang)) snprintf(dst->lang, sizeof dst->lang, "%s", slang->valuestring);
    if (cJSON_IsString(slabel)) snprintf(dst->label, sizeof dst->label, "%s", slabel->valuestring);
    if (!dst->label[0] && dst->lang[0]) {
      snprintf(dst->label, sizeof dst->label, "%s", lang_label(dst->lang));
    }
  }
}

static void on_addon_streams(int st, const unsigned char *body, size_t len, void *ud) {
  (void)len;
  ReqCtx *rq = ud;
  StreamsCtx *ctx = rq->shared;
  char aname[48];
  snprintf(aname, sizeof aname, "%s", rq->addonName);
  free(rq);

  if (ctx->gen != g_streamGen) {
    ctx->pending--;
    if (ctx->pending <= 0) ctx_free(ctx);
    return;
  }

  if (st == 401 || st == 403) {
    record_notice(aname, "Auth error (re-configure addon in Stremio and re-sync)");
  } else if (st >= 200 && st < 300 && body) {
    cJSON *j = net_json(body);
    const cJSON *errObj = j ? cJSON_GetObjectItem(j, "error") : NULL;
    if (cJSON_IsString(errObj) && *errObj->valuestring) {
      record_notice(aname, errObj->valuestring);
    }
    const cJSON *arr = j ? cJSON_GetObjectItem(j, "streams") : NULL;
    if (cJSON_IsArray(arr)) {
      const cJSON *el;
      cJSON_ArrayForEach(el, arr) {
        const cJSON *nm = cJSON_GetObjectItem(el, "name");
        const cJSON *tl = cJSON_GetObjectItem(el, "title");
        const cJSON *ds = cJSON_GetObjectItem(el, "description");
        const char *ns = cJSON_IsString(nm) ? nm->valuestring : "";
        const char *ts = cJSON_IsString(tl) ? tl->valuestring : (cJSON_IsString(ds) ? ds->valuestring : "");

        char combined[512];
        snprintf(combined, sizeof combined, "%s %s", ns, ts);
        for (char *p = combined; *p; p++) if (*p == '\n' || *p == '\r') *p = ' ';

        /* Detect addon config/error info cards (e.g. MediaFusion "not configured") */
        if (is_addon_error_card(combined)) {
          record_notice(aname, ts[0] ? ts : (ns[0] ? ns : "Addon is not configured properly."));
          continue;
        }

        const cJSON *u = cJSON_GetObjectItem(el, "url");
        if (!cJSON_IsString(u) || strncasecmp(u->valuestring, "https://", 8) != 0) {
          if (cJSON_IsString(cJSON_GetObjectItem(el, "infoHash"))) ctx->p2pSkipped++;
          else if (cJSON_IsString(cJSON_GetObjectItem(el, "externalUrl"))) ctx->extSkipped++;
          continue;
        }

        /* Copy into OTV_URL_MAX buffer before deduplicating */
        char urlBuf[OTV_URL_MAX];
        snprintf(urlBuf, sizeof urlBuf, "%s", u->valuestring);
        int dup = 0;
        for (int i = 0; i < ctx->count; i++) {
          if (strcmp(ctx->list[i].url, urlBuf) == 0) { dup = 1; break; }
        }
        if (dup) continue;

        if (!ctx_ensure_cap(ctx, ctx->count + 1)) break;

        StreamCandidate *sc = &ctx->list[ctx->count++];
        memset(sc, 0, sizeof *sc);
        snprintf(sc->url, sizeof sc->url, "%s", urlBuf);
        snprintf(sc->addonName, sizeof sc->addonName, "%s", aname);
        snprintf(sc->title, sizeof sc->title, "%s", combined[0] ? combined : aname);

        parse_behavior_hints(sc, el, combined);
        parse_embedded_subtitles(sc, el);

        char metaBuf[768];
        snprintf(metaBuf, sizeof metaBuf, "%s %s", combined, sc->filename);
        classify_stream(sc, metaBuf, sc->url);
        if (ctx->isLiveType) sc->isLive = 1;

        sc->score = streams_score_candidate(sc, ctx->primaryLang, ctx->secondaryLang);
      }
    }
    if (j) net_json_free(j);
  }

  ctx->pending--;
  if (ctx->pending <= 0 && ctx->count == 0 && !g_lastNotice[0]) {
    if (ctx->p2pSkipped > 0) {
      snprintf(g_lastNotice, sizeof g_lastNotice,
               "Only P2P/torrent streams returned (no Debrid HTTPS link).");
    } else if (ctx->extSkipped > 0) {
      snprintf(g_lastNotice, sizeof g_lastNotice,
               "Addon returned external links only (no direct playable URL).");
    }
  }
  if (ctx->count > 1) {
    qsort(ctx->list, (size_t)ctx->count, sizeof(StreamCandidate), cmp_stream_desc);
  }
  int outCount = ctx->count < STREAMS_MAX ? ctx->count : STREAMS_MAX;
  if (ctx->cb) ctx->cb(ctx->list, outCount, ctx->pending, ctx->ud);
  if (ctx->pending <= 0) ctx_free(ctx);
}

void streams_cancel(void) { g_streamGen++; g_lastNotice[0] = 0; }

void streams_fetch(const char *type, const char *id, int season, int episode,
                   StreamsDoneCb cb, void *ud) {
  g_streamGen++;
  g_lastNotice[0] = 0;
  if (!type || !*type || !id || !*id) {
    if (cb) cb(NULL, 0, 0, ud);
    return;
  }

  StreamsCtx *ctx = calloc(1, sizeof *ctx);
  if (!ctx) {
    if (cb) cb(NULL, 0, 0, ud);
    return;
  }
  ctx->gen = g_streamGen;
  ctx->isLiveType = (strcasecmp(type, "tv") == 0 || strcasecmp(type, "channel") == 0);
  ctx->cb = cb;
  ctx->ud = ud;
  snprintf(ctx->primaryLang, sizeof ctx->primaryLang, "%s",
           store_get(PREF_AUDIO_PRIMARY, PREF_AUDIO_PRIMARY_DEFAULT));
  snprintf(ctx->secondaryLang, sizeof ctx->secondaryLang, "%s",
           store_get(PREF_AUDIO_SECONDARY, PREF_AUDIO_SECONDARY_DEFAULT));

  int nAdd = stremio_addon_count();
  char encType[64], encId[256], path[OTV_URL_MAX];
  url_encode_seg(type, encType, sizeof encType);
  url_encode_seg(id, encId, sizeof encId);
  if (strcasecmp(type, "series") == 0 && season > 0 && episode > 0) {
    snprintf(path, sizeof path, "/stream/series/%s:%d:%d.json", encId, season, episode);
  } else {
    snprintf(path, sizeof path, "/stream/%s/%s.json", encType, encId);
  }

  for (int i = 0; i < nAdd; i++) {
    const StremioAddon *a = stremio_addon_get(i);
    if (!stremio_addon_matches(a, type, id)) continue;
    char url[OTV_URL_MAX * 2];
    stremio_build_url(a->baseUrl, a->query, path, url, sizeof url);
    if (!url[0]) continue;
    ReqCtx *rq = calloc(1, sizeof *rq);
    if (!rq) continue;
    rq->shared = ctx;
    snprintf(rq->addonName, sizeof rq->addonName, "%s", a->name[0] ? a->name : a->id);
    ctx->pending++;
    net_get_timeout(url, 15000, on_addon_streams, rq);
  }

  if (ctx->pending == 0) {
    snprintf(g_lastNotice, sizeof g_lastNotice,
             "No synced stream addons support %s (%s).", type, id);
    if (cb) cb(NULL, 0, 0, ud);
    ctx_free(ctx);
  }
}

typedef struct {
  unsigned      gen;
  int           isSeries;
  int           season;
  int           episode;
  StreamsDoneCb cb;
  void         *ud;
} TmdbResCtx;

static void on_tmdb_ext_ids(int st, const unsigned char *body, size_t len, void *ud) {
  (void)len;
  TmdbResCtx *rc = ud;
  if (rc->gen != g_streamGen) { free(rc); return; }
  char imdb[32] = "";
  if (st >= 200 && st < 300 && body) {
    cJSON *j = net_json(body);
    if (j) {
      const cJSON *im = cJSON_GetObjectItem(j, "imdb_id");
      if (cJSON_IsString(im) && *im->valuestring) snprintf(imdb, sizeof imdb, "%s", im->valuestring);
      else {
        const cJSON *ext = cJSON_GetObjectItem(j, "external_ids");
        const cJSON *eim = ext ? cJSON_GetObjectItem(ext, "imdb_id") : NULL;
        if (cJSON_IsString(eim) && *eim->valuestring) snprintf(imdb, sizeof imdb, "%s", eim->valuestring);
      }
      net_json_free(j);
    }
  }
  if (imdb[0]) {
    streams_fetch(rc->isSeries ? "series" : "movie", imdb, rc->season, rc->episode, rc->cb, rc->ud);
  } else if (rc->cb) {
    rc->cb(NULL, 0, 0, rc->ud);
  }
  free(rc);
}

static void fetch_tmdb_imdb(int tmdbId, int isSeries, int season, int episode, StreamsDoneCb cb, void *ud) {
  const char *key = tmdb_api_key();
  if (!key || !*key || tmdbId <= 0) {
    if (cb) cb(NULL, 0, 0, ud);
    return;
  }
  g_streamGen++;
  TmdbResCtx *rc = calloc(1, sizeof *rc);
  if (!rc) {
    if (cb) cb(NULL, 0, 0, ud);
    return;
  }
  rc->gen = g_streamGen;
  rc->isSeries = isSeries;
  rc->season = season;
  rc->episode = episode;
  rc->cb = cb;
  rc->ud = ud;

  char url[OTV_URL_MAX];
  snprintf(url, sizeof url,
           "https://api.themoviedb.org/3/%s/%d?api_key=%s&append_to_response=external_ids",
           isSeries ? "tv" : "movie", tmdbId, key);
  net_get_timeout(url, 10000, on_tmdb_ext_ids, rc);
}

void streams_fetch_tmdb_movie(int tmdbId, StreamsDoneCb cb, void *ud) {
  fetch_tmdb_imdb(tmdbId, 0, 0, 0, cb, ud);
}
void streams_fetch_tmdb_series(int tmdbId, int season, int episode, StreamsDoneCb cb, void *ud) {
  fetch_tmdb_imdb(tmdbId, 1, season, episode, cb, ud);
}
