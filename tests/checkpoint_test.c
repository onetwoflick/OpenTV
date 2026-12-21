#include <stdint.h>
#include "core/checkpoint.h"

static int check(int cond, int code) { return cond ? 0 : code; }

int run_tests(void) {
  PlaybackCheckpoint c = {0};
  int r = 0;

  /* Live TV never saves, even forced */
  if ((r = check(checkpoint_due(&c, 50000, VID_PLAYING, 120.0, 3600.0, 1, 0, 1) == 0, 1))) return r;

  /* Seeking never saves, even forced */
  if ((r = check(checkpoint_due(&c, 50000, VID_PLAYING, 120.0, 3600.0, 0, 1, 1) == 0, 2))) return r;

  /* Below 10s minimum or NaN never saves */
  if ((r = check(checkpoint_due(&c, 50000, VID_PLAYING, 0.0, 3600.0, 0, 0, 1) == 0, 3))) return r;
  if ((r = check(checkpoint_due(&c, 50000, VID_PLAYING, 9.99, 3600.0, 0, 0, 1) == 0, 4))) return r;
  double nan = 0.0 / 0.0;
  if ((r = check(checkpoint_due(&c, 50000, VID_PLAYING, nan, 3600.0, 0, 0, 1) == 0, 5))) return r;

  /* Periodic playing save respects 30s throttle */
  c = (PlaybackCheckpoint){.lastMs = 1000};
  if ((r = check(checkpoint_due(&c, 30999, VID_PLAYING, 30.0, 3600.0, 0, 0, 0) == 0, 6))) return r;
  if ((r = check(checkpoint_due(&c, 31000, VID_PLAYING, 30.0, 3600.0, 0, 0, 0) == 1, 7))) return r;
  if ((r = check(c.position == 30.0 && c.duration == 3600.0 && c.completed == 0, 8))) return r;

  /* Duplicate suppression on identical position/duration */
  if ((r = check(checkpoint_due(&c, 90000, VID_PLAYING, 30.0, 3600.0, 0, 0, 1) == 0, 9))) return r;

  /* Pause saves immediately even within 30s */
  if ((r = check(checkpoint_due(&c, 35000, VID_PAUSED, 34.0, 3600.0, 0, 0, 0) == 1, 10))) return r;
  if ((r = check(c.position == 34.0, 11))) return r;

  /* Paused seek saves new position immediately */
  if ((r = check(checkpoint_due(&c, 36000, VID_PAUSED, 120.0, 3600.0, 0, 0, 0) == 1, 12))) return r;
  if ((r = check(c.position == 120.0, 13))) return r;

  /* Unknown duration (0.0) still saves progress and never marks complete */
  if ((r = check(checkpoint_due(&c, 66000, VID_PLAYING, 150.0, 0.0, 0, 0, 0) == 1, 14))) return r;
  if ((r = check(c.completed == 0 && c.duration == 0.0, 15))) return r;

  /* Tick counter wraparound works with unsigned subtraction */
  c = (PlaybackCheckpoint){.lastMs = 0xFFFFFE00u};
  if ((r = check(checkpoint_due(&c, 30000u, VID_PLAYING, 45.0, 3600.0, 0, 0, 0) == 1, 16))) return r;

  /* Short video (<= 60s) never marks completed */
  c = (PlaybackCheckpoint){.lastMs = 0};
  if ((r = check(checkpoint_due(&c, 40000, VID_PLAYING, 59.0, 60.0, 0, 0, 0) == 1, 17))) return r;
  if ((r = check(c.completed == 0, 18))) return r;

  /* Completion (> 94% on video > 60s) saves once and suppresses duplicates */
  c = (PlaybackCheckpoint){.lastMs = 0};
  if ((r = check(checkpoint_due(&c, 5000, VID_PLAYING, 95.0, 100.0, 0, 0, 0) == 1, 19))) return r;
  if ((r = check(c.completed == 1, 20))) return r;
  if ((r = check(checkpoint_due(&c, 60000, VID_PLAYING, 98.0, 100.0, 0, 0, 1) == 0, 21))) return r;

  /* Backward seek after completion saves immediately */
  if ((r = check(checkpoint_due(&c, 61000, VID_PLAYING, 50.0, 100.0, 0, 0, 0) == 1, 22))) return r;
  if ((r = check(c.completed == 0 && c.position == 50.0, 23))) return r;

  /* Buffering and error only save when forced */
  c = (PlaybackCheckpoint){.lastMs = 0};
  if ((r = check(checkpoint_due(&c, 40000, VID_BUFFERING, 25.0, 100.0, 0, 0, 0) == 0, 24))) return r;
  if ((r = check(checkpoint_due(&c, 40000, VID_ERROR, 25.0, 100.0, 0, 0, 0) == 0, 25))) return r;
  if ((r = check(checkpoint_due(&c, 40000, VID_BUFFERING, 25.0, 100.0, 0, 0, 1) == 1, 26))) return r;
  if ((r = check(checkpoint_due(&c, 41000, VID_ERROR, 30.0, 100.0, 0, 0, 1) == 1, 27))) return r;

  /* Ended state saves even without force */
  c = (PlaybackCheckpoint){.lastMs = 0};
  if ((r = check(checkpoint_due(&c, 1000, VID_ENDED, 100.0, 100.0, 0, 0, 0) == 1, 28))) return r;
  if ((r = check(c.completed == 1, 29))) return r;

  return 0;
}
