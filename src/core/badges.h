#ifndef OPENTV_BADGES_H
#define OPENTV_BADGES_H

#include <stddef.h>
#include <stdint.h>
#ifndef OPENTV_BADGES_FREESTANDING
#include <string.h>
#endif

/* Pure word-boundary quality badge detector for Movie/Series/Live titles & stream metadata.
   Returns one of: "", "DV", "4K", "HDR", "FHD", "HD", "SD". */

static inline int bg_is_sep(char c) {
  return c == '\0' || c == ' ' || c == '\t' || c == '-' || c == '_' ||
         c == '.' || c == '|' || c == '/' || c == '(' || c == ')' ||
         c == '[' || c == ']' || c == ':' || c == ',';
}

static inline char bg_lo(char c) {
  return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static inline int bg_has_token(const char *s, const char *tok) {
  if (!s || !tok || !*tok) return 0;
  size_t tlen = 0;
  while (tok[tlen]) tlen++;
  for (size_t i = 0; s[i]; i++) {
    if (i > 0 && !bg_is_sep(s[i - 1])) continue;
    size_t j = 0;
    while (j < tlen && s[i + j] && bg_lo(s[i + j]) == bg_lo(tok[j])) j++;
    if (j == tlen && bg_is_sep(s[i + j])) return 1;
  }
  return 0;
}

static inline const char *quality_badge_of(const char *title, const char *category) {
  const char *srcs[2] = { title, category };
  /* Highest priority first */
  for (int k = 0; k < 2; k++) {
    const char *s = srcs[k];
    if (!s || !*s) continue;
    if (bg_has_token(s, "dv") || bg_has_token(s, "dovi") || bg_has_token(s, "dolby vision")) return "DV";
  }
  for (int k = 0; k < 2; k++) {
    const char *s = srcs[k];
    if (!s || !*s) continue;
    if (bg_has_token(s, "4k") || bg_has_token(s, "uhd") || bg_has_token(s, "2160p")) return "4K";
  }
  for (int k = 0; k < 2; k++) {
    const char *s = srcs[k];
    if (!s || !*s) continue;
    if (bg_has_token(s, "hdr10+") || bg_has_token(s, "hdr10") || bg_has_token(s, "hdr")) return "HDR";
  }
  for (int k = 0; k < 2; k++) {
    const char *s = srcs[k];
    if (!s || !*s) continue;
    if (bg_has_token(s, "fhd") || bg_has_token(s, "1080p") || bg_has_token(s, "1080i")) return "FHD";
  }
  for (int k = 0; k < 2; k++) {
    const char *s = srcs[k];
    if (!s || !*s) continue;
    if (bg_has_token(s, "hd") || bg_has_token(s, "720p")) return "HD";
  }
  for (int k = 0; k < 2; k++) {
    const char *s = srcs[k];
    if (!s || !*s) continue;
    if (bg_has_token(s, "sd") || bg_has_token(s, "480p")) return "SD";
  }
  return "";
}

#endif
