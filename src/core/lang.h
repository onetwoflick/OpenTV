#ifndef OTV_LANG_H
#define OTV_LANG_H

#include <stddef.h>

/* Shared language preference keys & defaults (Settings, Stream Ranker, Media3 Track Selector) */
#define PREF_AUDIO_PRIMARY           "pref_audio_primary"
#define PREF_AUDIO_SECONDARY         "pref_audio_secondary"
#define PREF_SUBTITLE_DEFAULT        "pref_subtitle_default"

#define PREF_AUDIO_PRIMARY_DEFAULT   "ml"
#define PREF_AUDIO_SECONDARY_DEFAULT "en"
#define PREF_SUBTITLE_DEFAULT_VAL    "off"

typedef struct {
  const char *iso2;
  const char *iso3;
  const char *iso3Alt;
  const char *label;
} OtvLangDef;

static const OtvLangDef OTV_LANG_TABLE[] = {
  { "ml",   "mal",  "",    "Malayalam" },
  { "en",   "eng",  "",    "English"   },
  { "hi",   "hin",  "",    "Hindi"     },
  { "ta",   "tam",  "",    "Tamil"     },
  { "te",   "tel",  "",    "Telugu"    },
  { "kn",   "kan",  "",    "Kannada"   },
  { "es",   "spa",  "",    "Spanish"   },
  { "fr",   "fre",  "fra", "French"    },
  { "ja",   "jpn",  "",    "Japanese"  },
  { "ko",   "kor",  "",    "Korean"    },
  { "ar",   "ara",  "",    "Arabic"    },
  { "orig", "und",  "",    "Original"  },
  { "off",  "none", "",    "Off"       }
};

#define OTV_LANG_COUNT ((int)(sizeof(OTV_LANG_TABLE) / sizeof(OTV_LANG_TABLE[0])))

static inline char otv_lang_lower(char c) {
  return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static inline int otv_lang_eq_ci(const char *a, const char *b) {
  if (!a || !b) return 0;
  while (*a && *b) {
    if (otv_lang_lower(*a) != otv_lang_lower(*b)) return 0;
    a++;
    b++;
  }
  return *a == *b;
}

static inline int otv_lang_is_alnum(unsigned char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

/* Case-insensitive whole-word match (so "en" matches "[EN]" / "eng" / "English", not "when"). */
static inline int otv_lang_has_word_ci(const char *hay, const char *needle) {
  if (!hay || !needle || !*needle) return 0;
  size_t nlen = 0;
  while (needle[nlen]) nlen++;
  for (size_t i = 0; hay[i]; i++) {
    if (i > 0 && otv_lang_is_alnum((unsigned char)hay[i - 1])) continue;
    size_t j = 0;
    while (j < nlen && hay[i + j] && otv_lang_lower(hay[i + j]) == otv_lang_lower(needle[j])) {
      j++;
    }
    if (j == nlen && !otv_lang_is_alnum((unsigned char)hay[i + j])) return 1;
  }
  return 0;
}

static inline const OtvLangDef *lang_find(const char *code) {
  if (!code || !*code) return NULL;
  for (int i = 0; i < OTV_LANG_COUNT; i++) {
    const OtvLangDef *d = &OTV_LANG_TABLE[i];
    if (otv_lang_eq_ci(code, d->iso2) ||
        otv_lang_eq_ci(code, d->iso3) ||
        (d->iso3Alt[0] && otv_lang_eq_ci(code, d->iso3Alt)) ||
        otv_lang_eq_ci(code, d->label)) {
      return d;
    }
  }
  return NULL;
}

static inline const char *lang_iso2(const char *code) {
  const OtvLangDef *d = lang_find(code);
  return d ? d->iso2 : (code && *code ? code : "");
}

static inline const char *lang_iso3(const char *code) {
  const OtvLangDef *d = lang_find(code);
  return d ? d->iso3 : (code && *code ? code : "");
}

static inline const char *lang_label(const char *code) {
  const OtvLangDef *d = lang_find(code);
  return d ? d->label : (code && *code ? code : "Unknown");
}

static inline int lang_match_text(const char *text, const char *code) {
  if (!text || !*text || !code || !*code) return 0;
  const OtvLangDef *d = lang_find(code);
  if (!d) return otv_lang_has_word_ci(text, code);
  if (otv_lang_eq_ci(d->iso2, "off") || otv_lang_eq_ci(d->iso2, "orig")) return 0;
  if (otv_lang_has_word_ci(text, d->iso2)) return 1;
  if (otv_lang_has_word_ci(text, d->iso3)) return 1;
  if (d->iso3Alt[0] && otv_lang_has_word_ci(text, d->iso3Alt)) return 1;
  if (otv_lang_has_word_ci(text, d->label)) return 1;
  return 0;
}

#endif
