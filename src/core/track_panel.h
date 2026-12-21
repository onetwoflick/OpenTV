#ifndef OPENTV_TRACK_PANEL_H
#define OPENTV_TRACK_PANEL_H

#include "core/video.h"
#include <stdint.h>
#ifndef OPENTV_TRACK_FREESTANDING
#include <stdio.h>
#include <string.h>
#endif

/* Pure helpers for Audio & Subtitle track panels:
   - Human-readable language names, codecs, and channel layouts
   - Origin-inspired forced subtitle detection (flag + multilingual name heuristics)
   - Live subtitle style cycling matching video_atv.c & settings.c keys */

static inline int tp_eq_ci(const char *a, const char *b) {
  if (!a || !b) return 0;
  while (*a && *b) {
    char ca = *a >= 'A' && *a <= 'Z' ? (char)(*a + 32) : *a;
    char cb = *b >= 'A' && *b <= 'Z' ? (char)(*b + 32) : *b;
    if (ca != cb) return 0;
    a++; b++;
  }
  return *a == *b;
}

static inline int tp_contains_ci(const char *hay, const char *needle) {
  if (!hay || !needle || !*needle) return 0;
  for (size_t i = 0; hay[i]; i++) {
    size_t j = 0;
    while (hay[i + j] && needle[j]) {
      char ca = hay[i + j] >= 'A' && hay[i + j] <= 'Z' ? (char)(hay[i + j] + 32) : hay[i + j];
      char cb = needle[j] >= 'A' && needle[j] <= 'Z' ? (char)(needle[j] + 32) : needle[j];
      if (ca != cb) break;
      j++;
    }
    if (!needle[j]) return 1;
  }
  return 0;
}

static inline void tp_copy(char *dst, size_t cap, const char *src) {
  if (!dst || cap == 0) return;
  size_t i = 0;
  if (src) {
    while (src[i] && i + 1 < cap) { dst[i] = src[i]; i++; }
  }
  dst[i] = '\0';
}

static inline void tp_append(char *dst, size_t cap, const char *src) {
  if (!dst || !src || cap == 0) return;
  size_t len = 0;
  while (dst[len] && len < cap) len++;
  size_t i = 0;
  while (src[i] && len + 1 < cap) { dst[len++] = src[i++]; }
  dst[len] = '\0';
}

static inline const char *track_lang_name(const char *code, char *fallback, size_t cap) {
  if (!code || !*code || tp_eq_ci(code, "und") || tp_eq_ci(code, "unknown")) return "Unknown";
  if (tp_eq_ci(code, "en") || tp_eq_ci(code, "eng")) return "English";
  if (tp_eq_ci(code, "ml") || tp_eq_ci(code, "mal")) return "Malayalam";
  if (tp_eq_ci(code, "ta") || tp_eq_ci(code, "tam")) return "Tamil";
  if (tp_eq_ci(code, "te") || tp_eq_ci(code, "tel")) return "Telugu";
  if (tp_eq_ci(code, "kn") || tp_eq_ci(code, "kan")) return "Kannada";
  if (tp_eq_ci(code, "hi") || tp_eq_ci(code, "hin")) return "Hindi";
  if (tp_eq_ci(code, "es") || tp_eq_ci(code, "spa")) return "Spanish";
  if (tp_eq_ci(code, "fr") || tp_eq_ci(code, "fre") || tp_eq_ci(code, "fra")) return "French";
  if (tp_eq_ci(code, "de") || tp_eq_ci(code, "ger") || tp_eq_ci(code, "deu")) return "German";
  if (tp_eq_ci(code, "it") || tp_eq_ci(code, "ita")) return "Italian";
  if (tp_eq_ci(code, "pt") || tp_eq_ci(code, "por")) return "Portuguese";
  if (tp_eq_ci(code, "ru") || tp_eq_ci(code, "rus")) return "Russian";
  if (tp_eq_ci(code, "ar") || tp_eq_ci(code, "ara")) return "Arabic";
  if (tp_eq_ci(code, "ja") || tp_eq_ci(code, "jpn")) return "Japanese";
  if (tp_eq_ci(code, "ko") || tp_eq_ci(code, "kor")) return "Korean";
  if (tp_eq_ci(code, "zh") || tp_eq_ci(code, "zho") || tp_eq_ci(code, "chi")) return "Chinese";
  if (tp_eq_ci(code, "nl") || tp_eq_ci(code, "dut") || tp_eq_ci(code, "nld")) return "Dutch";
  if (tp_eq_ci(code, "tr") || tp_eq_ci(code, "tur")) return "Turkish";
  if (tp_eq_ci(code, "pl") || tp_eq_ci(code, "pol")) return "Polish";
  if (tp_eq_ci(code, "sv") || tp_eq_ci(code, "swe")) return "Swedish";
  if (fallback && cap > 1) {
    size_t i = 0;
    while (code[i] && i + 1 < cap) {
      char c = code[i];
      fallback[i] = (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
      i++;
    }
    fallback[i] = '\0';
    return fallback;
  }
  return code;
}

static inline const char *track_codec_label(const char *codec) {
  if (!codec || !*codec) return "";
  if (tp_eq_ci(codec, "eac3")) return "E-AC3";
  if (tp_eq_ci(codec, "ac3")) return "AC3";
  if (tp_eq_ci(codec, "ac4")) return "AC4";
  if (tp_eq_ci(codec, "dts")) return "DTS";
  if (tp_eq_ci(codec, "dts-hd")) return "DTS-HD";
  if (tp_eq_ci(codec, "dts-x")) return "DTS:X";
  if (tp_eq_ci(codec, "truehd")) return "TrueHD";
  if (tp_eq_ci(codec, "aac")) return "AAC";
  if (tp_eq_ci(codec, "opus")) return "Opus";
  if (tp_eq_ci(codec, "flac")) return "FLAC";
  if (tp_eq_ci(codec, "mp3") || tp_eq_ci(codec, "mpeg")) return "MP3";
  if (tp_contains_ci(codec, "subrip") || tp_contains_ci(codec, "x-sub") || tp_eq_ci(codec, "application/x-s") || tp_eq_ci(codec, "srt")) return "SRT";
  if (tp_contains_ci(codec, "vtt")) return "VTT";
  if (tp_contains_ci(codec, "ssa") || tp_contains_ci(codec, "ass")) return "ASS/SSA";
  if (tp_contains_ci(codec, "pgs")) return "PGS";
  if (tp_contains_ci(codec, "vobsub")) return "VobSub";
  return codec;
}

static inline const char *track_channels_label(int ch) {
  if (ch == 1) return "1.0";
  if (ch == 2) return "2.0";
  if (ch == 6) return "5.1";
  if (ch == 8) return "7.1";
  return "";
}

/* Fold to lower-case space-delimited words for accurate whole-word forced matching. */
static inline void tp_fold_words(const char *src, char *out, size_t cap) {
  size_t n = 0;
  if (cap < 3) { if (cap) out[0] = '\0'; return; }
  out[n++] = ' ';
  for (const unsigned char *p = (const unsigned char *)(src ? src : ""); *p && n + 2 < cap; p++) {
    unsigned char c = *p;
    if (c >= 'A' && c <= 'Z') c = (unsigned char)(c + 32);
    int alnum = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    if (alnum) out[n++] = (char)c;
    else if (out[n - 1] != ' ') out[n++] = ' ';
  }
  if (out[n - 1] != ' ') out[n++] = ' ';
  out[n] = '\0';
}

static inline int tp_has_word(const char *folded, const char *word) {
  char pat[48];
  size_t i = 0;
  pat[i++] = ' ';
  while (word[i - 1] && i + 2 < sizeof pat) { pat[i] = word[i - 1]; i++; }
  pat[i++] = ' ';
  pat[i] = '\0';
  return tp_contains_ci(folded, pat);
}

static inline int track_is_forced(const VidTrack *t) {
  if (!t) return 0;
  if (t->forced) return 1;
  if (!t->name[0]) return 0;
  char f[128];
  tp_fold_words(t->name, f, sizeof f);
  static const char *const NOT[] = { "unforced", "notforced", "not forced", "non forced", "no forced", "full", NULL };
  for (int i = 0; NOT[i]; i++) if (tp_has_word(f, NOT[i])) return 0;
  static const char *const WORDS[] = {
    "forced", "forcee", "forcees", "forzado", "forzada", "forzato", "forzata",
    "forcado", "forcada", "erzwungen", "geforceerd", "wymuszony", "pakotettu",
    "tvungen", "zorunlu", "foreign only", "foreign parts", "foreign dialogue",
    "signs and songs", "signs songs", "signs", NULL
  };
  for (int i = 0; WORDS[i]; i++) if (tp_has_word(f, WORDS[i])) return 1;
  return 0;
}

static inline void track_format_audio_detail(const VidTrack *t, int playsHere, char *out, size_t cap) {
  if (!t || !out || cap == 0) return;
  out[0] = '\0';
  const char *cc = track_codec_label(t->codec);
  const char *ch = track_channels_label(t->channels);
  if (cc[0]) tp_append(out, cap, cc);
  if (ch[0]) {
    if (out[0]) tp_append(out, cap, " ");
    tp_append(out, cap, ch);
  }
  if (playsHere == 0) {
    if (out[0]) tp_append(out, cap, "  \xc2\xb7  ");
    tp_append(out, cap, "Unsupported");
  }
}

static inline void track_format_sub_detail(const VidTrack *t, char *out, size_t cap) {
  if (!t || !out || cap == 0) return;
  out[0] = '\0';
  if (track_is_forced(t)) tp_append(out, cap, "Forced");
  const char *cc = track_codec_label(t->codec);
  if (cc[0]) {
    if (out[0]) tp_append(out, cap, "  \xc2\xb7  ");
    tp_append(out, cap, cc);
  }
}

static inline const char *track_next_sub_size(const char *cur) {
  if (tp_eq_ci(cur, "85")) return "100";
  if (tp_eq_ci(cur, "100")) return "120";
  if (tp_eq_ci(cur, "120")) return "140";
  return "85";
}

static inline const char *track_next_sub_pos(const char *cur) {
  if (tp_eq_ci(cur, "6")) return "9";
  if (tp_eq_ci(cur, "9")) return "14";
  return "6";
}

static inline const char *track_next_sub_style(const char *cur) {
  if (tp_eq_ci(cur, "white_outline")) return "yellow_outline";
  if (tp_eq_ci(cur, "yellow_outline")) return "white_box";
  return "white_outline";
}

static inline const char *track_style_label(const char *cur) {
  if (tp_eq_ci(cur, "yellow_outline")) return "Yellow / Outline";
  if (tp_eq_ci(cur, "white_box")) return "White / Soft Box";
  return "White / Outline";
}

#endif
