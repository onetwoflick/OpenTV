#include <stddef.h>
#include <stdint.h>

void *memset(void *dst, int c, size_t n) {
  unsigned char *p = (unsigned char *)dst;
  while (n--) *p++ = (unsigned char)c;
  return dst;
}

static int streq(const char *a, const char *b) {
  size_t i = 0;
  while (a[i] && b[i]) {
    if (a[i] != b[i]) return 0;
    i++;
  }
  return a[i] == b[i];
}

#include "core/track_panel.h"

static int check(int cond, int code) { return cond ? 0 : code; }

int run_track_panel_tests(void) {
  char fb[16], buf[128];
  int rc = 0;

  /* 1. Language code -> display name */
  if ((rc = check(streq(track_lang_name("en", fb, sizeof fb), "English"), 1))) return rc;
  if ((rc = check(streq(track_lang_name("ENG", fb, sizeof fb), "English"), 2))) return rc;
  if ((rc = check(streq(track_lang_name("ml", fb, sizeof fb), "Malayalam"), 3))) return rc;
  if ((rc = check(streq(track_lang_name("mal", fb, sizeof fb), "Malayalam"), 4))) return rc;
  if ((rc = check(streq(track_lang_name("ta", fb, sizeof fb), "Tamil"), 5))) return rc;
  if ((rc = check(streq(track_lang_name("hi", fb, sizeof fb), "Hindi"), 6))) return rc;
  if ((rc = check(streq(track_lang_name("und", fb, sizeof fb), "Unknown"), 7))) return rc;
  if ((rc = check(streq(track_lang_name("", fb, sizeof fb), "Unknown"), 8))) return rc;
  if ((rc = check(streq(track_lang_name("xyz", fb, sizeof fb), "XYZ"), 9))) return rc;

  /* 2. Codec & channel labels */
  if ((rc = check(streq(track_codec_label("eac3"), "E-AC3"), 10))) return rc;
  if ((rc = check(streq(track_codec_label("dts-hd"), "DTS-HD"), 11))) return rc;
  if ((rc = check(streq(track_codec_label("dts-x"), "DTS:X"), 12))) return rc;
  if ((rc = check(streq(track_codec_label("truehd"), "TrueHD"), 13))) return rc;
  if ((rc = check(streq(track_codec_label("application/x-subrip"), "SRT"), 14))) return rc;
  if ((rc = check(streq(track_codec_label("text/vtt"), "VTT"), 15))) return rc;
  if ((rc = check(streq(track_codec_label("text/x-ssa"), "ASS/SSA"), 16))) return rc;
  if ((rc = check(streq(track_codec_label("application/pgs"), "PGS"), 17))) return rc;
  if ((rc = check(streq(track_channels_label(6), "5.1"), 18))) return rc;
  if ((rc = check(streq(track_channels_label(8), "7.1"), 19))) return rc;
  if ((rc = check(streq(track_channels_label(2), "2.0"), 20))) return rc;
  if ((rc = check(streq(track_channels_label(0), ""), 21))) return rc;

  /* 3. Forced subtitle detection */
  VidTrack t;
  memset(&t, 0, sizeof t);
  t.forced = 1;
  if ((rc = check(track_is_forced(&t) == 1, 22))) return rc;

  t.forced = 0;
  tp_copy(t.name, sizeof t.name, "English Forced");
  if ((rc = check(track_is_forced(&t) == 1, 23))) return rc;
  tp_copy(t.name, sizeof t.name, "Signs & Songs");
  if ((rc = check(track_is_forced(&t) == 1, 24))) return rc;
  tp_copy(t.name, sizeof t.name, "Spanish (Forzado)");
  if ((rc = check(track_is_forced(&t) == 1, 25))) return rc;
  tp_copy(t.name, sizeof t.name, "Foreign Only");
  if ((rc = check(track_is_forced(&t) == 1, 26))) return rc;
  tp_copy(t.name, sizeof t.name, "German Erzwungen");
  if ((rc = check(track_is_forced(&t) == 1, 27))) return rc;

  /* Negatives */
  tp_copy(t.name, sizeof t.name, "English Unforced");
  if ((rc = check(track_is_forced(&t) == 0, 28))) return rc;
  tp_copy(t.name, sizeof t.name, "English Full");
  if ((rc = check(track_is_forced(&t) == 0, 29))) return rc;
  tp_copy(t.name, sizeof t.name, "Not Forced");
  if ((rc = check(track_is_forced(&t) == 0, 30))) return rc;
  tp_copy(t.name, sizeof t.name, "Force Awakens");
  if ((rc = check(track_is_forced(&t) == 0, 31))) return rc;

  /* 4. Audio & subtitle detail formatting */
  memset(&t, 0, sizeof t);
  tp_copy(t.codec, sizeof t.codec, "eac3");
  t.channels = 6;
  track_format_audio_detail(&t, 1, buf, sizeof buf);
  if ((rc = check(streq(buf, "E-AC3 5.1"), 32))) return rc;
  track_format_audio_detail(&t, 0, buf, sizeof buf);
  if ((rc = check(streq(buf, "E-AC3 5.1  \xc2\xb7  Unsupported"), 33))) return rc;

  memset(&t, 0, sizeof t);
  tp_copy(t.codec, sizeof t.codec, "application/x-subrip");
  tp_copy(t.name, sizeof t.name, "English Forced");
  track_format_sub_detail(&t, buf, sizeof buf);
  if ((rc = check(streq(buf, "Forced  \xc2\xb7  SRT"), 34))) return rc;
  tp_copy(t.name, sizeof t.name, "English Full");
  track_format_sub_detail(&t, buf, sizeof buf);
  if ((rc = check(streq(buf, "SRT"), 35))) return rc;

  /* 5. Live style cycling */
  if ((rc = check(streq(track_next_sub_size("85"), "100"), 36))) return rc;
  if ((rc = check(streq(track_next_sub_size("100"), "120"), 37))) return rc;
  if ((rc = check(streq(track_next_sub_size("120"), "140"), 38))) return rc;
  if ((rc = check(streq(track_next_sub_size("140"), "85"), 39))) return rc;
  if ((rc = check(streq(track_next_sub_pos("6"), "9"), 40))) return rc;
  if ((rc = check(streq(track_next_sub_pos("9"), "14"), 41))) return rc;
  if ((rc = check(streq(track_next_sub_pos("14"), "6"), 42))) return rc;
  if ((rc = check(streq(track_next_sub_style("white_outline"), "yellow_outline"), 43))) return rc;
  if ((rc = check(streq(track_next_sub_style("yellow_outline"), "white_box"), 44))) return rc;
  if ((rc = check(streq(track_next_sub_style("white_box"), "white_outline"), 45))) return rc;
  if ((rc = check(streq(track_style_label("white_box"), "White / Soft Box"), 46))) return rc;

  return 0;
}
