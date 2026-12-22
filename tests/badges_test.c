#define OPENTV_BADGES_FREESTANDING
#include "../src/core/badges.h"

static int str_eq(const char *a, const char *b) {
  while (*a && *b) {
    if (*a != *b) return 0;
    a++; b++;
  }
  return *a == *b;
}

static int g_pass = 0;
static int g_fail = 0;

static void expect_badge(const char *title, const char *cat, const char *want) {
  const char *got = quality_badge_of(title, cat);
  if (str_eq(got, want)) g_pass++;
  else g_fail++;
}

int run_badges_tests(void) {
  g_pass = 0;
  g_fail = 0;

  /* Priority ordering */
  expect_badge("Dune Part Two 2160p DV HDR", "", "DV");
  expect_badge("Interstellar [Dolby Vision] 4K", "", "DV");
  expect_badge("Oppenheimer DoVi UHD", "", "DV");
  expect_badge("Blade Runner 2099 4K", "", "4K");
  expect_badge("Top Gun Maverick (UHD)", "", "4K");
  expect_badge("Avatar 2160p", "", "4K");
  expect_badge("The Batman HDR10+", "", "HDR");
  expect_badge("Mad Max HDR10", "", "HDR");
  expect_badge("Matrix HDR", "", "HDR");
  expect_badge("Inception FHD 1080p", "", "FHD");
  expect_badge("Casino Royale 1080i", "", "FHD");
  expect_badge("NBC News HD", "", "HD");
  expect_badge("ESPN 720p", "", "HD");
  expect_badge("Classic TV SD", "", "SD");
  expect_badge("Archive 480p", "", "SD");

  /* Category fallback */
  expect_badge("Random Movie", "4K UHD MOVIES", "4K");
  expect_badge("Plain Title", "NETFLIX 4K", "4K");
  expect_badge("Local Channel", "US FHD", "FHD");
  expect_badge("News Feed", "Live HD", "HD");

  /* Word boundary false positives MUST NOT match */
  expect_badge("Shadow", "", "");
  expect_badge("Adventures", "", "");
  expect_badge("Hudson Hawk", "", "");
  expect_badge("Sunday Morning", "", "");
  expect_badge("Standard", "", "");
  expect_badge("Withdraw", "", "");
  expect_badge("Midnight", "", "");
  expect_badge("", "", "");
  expect_badge((const char *)0, (const char *)0, "");

  /* Delimiters */
  expect_badge("Movie.4K.Rip", "", "4K");
  expect_badge("Movie-FHD|EN", "", "FHD");
  expect_badge("Movie_DV_2025", "", "DV");
  expect_badge("Movie (HDR)", "", "HDR");

  return g_fail == 0 ? g_pass : -g_fail;
}
