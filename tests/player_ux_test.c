#include <stddef.h>
#include <stdint.h>

#define OPENTV_PUX_FREESTANDING
#include "core/player_ux.h"

static int check(int cond, int code) { return cond ? 0 : code; }

int run_player_ux_tests(void) {
  int rc = 0;
  int step = 0;

  /* 1. Accelerated seeking progression */
  SeekAccel s = {0};
  double p = 100.0;
  p = pux_seek_compute(&s, 1, p, 3600.0, 1000, &step);
  if ((rc = check(step == 10 && p == 110.0, 1))) return rc;
  p = pux_seek_compute(&s, 1, p, 3600.0, 1200, &step);
  if ((rc = check(step == 15 && p == 125.0, 2))) return rc;
  p = pux_seek_compute(&s, 1, p, 3600.0, 1400, &step);
  if ((rc = check(step == 30 && p == 155.0, 3))) return rc;
  p = pux_seek_compute(&s, 1, p, 3600.0, 1600, &step);
  if ((rc = check(step == 30 && p == 185.0, 4))) return rc;
  p = pux_seek_compute(&s, 1, p, 3600.0, 1800, &step);
  if ((rc = check(step == 60 && p == 245.0, 5))) return rc;
  p = pux_seek_compute(&s, 1, p, 3600.0, 2000, &step);
  if ((rc = check(step == 60 && p == 305.0, 6))) return rc;
  p = pux_seek_compute(&s, 1, p, 3600.0, 2200, &step);
  if ((rc = check(step == 120 && p == 425.0, 7))) return rc;

  /* Reversal resets to -10s */
  p = pux_seek_compute(&s, -1, p, 3600.0, 2300, &step);
  if ((rc = check(step == -10 && p == 415.0, 8))) return rc;

  /* Timeout (> 450ms) resets to 10s */
  p = pux_seek_compute(&s, -1, p, 3600.0, 2800, &step);
  if ((rc = check(step == -10 && p == 405.0, 9))) return rc;

  /* Clamp at 0 and duration */
  p = pux_seek_compute(&s, -1, 5.0, 3600.0, 5000, &step);
  if ((rc = check(p == 0.0, 10))) return rc;
  p = pux_seek_compute(&s, 1, 3595.0, 3600.0, 6000, &step);
  if ((rc = check(p == 3600.0, 11))) return rc;

  /* Unsigned wraparound preserves streak */
  pux_seek_reset(&s);
  p = pux_seek_compute(&s, 1, 100.0, 3600.0, 0xFFFFFF00u, &step);
  if ((rc = check(step == 10, 12))) return rc;
  p = pux_seek_compute(&s, 1, p, 3600.0, 0x00000040u, &step);
  if ((rc = check(step == 15, 13))) return rc;

  /* 2. Sleep timer presets, remaining time, wraparound, single expiration */
  if ((rc = check(pux_sleep_next_minutes(0) == 15, 20))) return rc;
  if ((rc = check(pux_sleep_next_minutes(15) == 30, 21))) return rc;
  if ((rc = check(pux_sleep_next_minutes(30) == 45, 22))) return rc;
  if ((rc = check(pux_sleep_next_minutes(45) == 60, 23))) return rc;
  if ((rc = check(pux_sleep_next_minutes(60) == 90, 24))) return rc;
  if ((rc = check(pux_sleep_next_minutes(90) == 0, 25))) return rc;

  SleepTimer st = {0};
  pux_sleep_set(&st, 15, 1000);
  if ((rc = check(st.active == 1 && pux_sleep_remaining_sec(&st, 1000) == 900, 26))) return rc;
  if ((rc = check(pux_sleep_tick(&st, 1000 + 899999u) == 0, 27))) return rc;
  if ((rc = check(pux_sleep_tick(&st, 1000 + 900000u) == 1, 28))) return rc;
  if ((rc = check(st.active == 0 && pux_sleep_tick(&st, 1000 + 950000u) == 0, 29))) return rc;

  /* 3. Next-episode countdown */
  NextEpPrompt np = {0};
  int rem = 0;
  /* Never on Live TV, missing next, short video, or > 30s left */
  if ((rc = check(pux_next_ep_tick(&np, 1, 1, 0, 0, 1180.0, 1200.0, 1000, &rem) == 0 && !np.active, 30))) return rc;
  if ((rc = check(pux_next_ep_tick(&np, 0, 0, 0, 0, 1180.0, 1200.0, 1000, &rem) == 0 && !np.active, 31))) return rc;
  if ((rc = check(pux_next_ep_tick(&np, 1, 0, 0, 0, 90.0, 100.0, 1000, &rem) == 0 && !np.active, 32))) return rc;
  if ((rc = check(pux_next_ep_tick(&np, 1, 0, 0, 0, 1100.0, 1200.0, 1000, &rem) == 0 && !np.active, 33))) return rc;

  /* Triggers in final 30s, holds while paused, fires after 10s playing */
  if ((rc = check(pux_next_ep_tick(&np, 1, 0, 0, 0, 1175.0, 1200.0, 1000, &rem) == 0 && np.active && rem == 10, 34))) return rc;
  if ((rc = check(pux_next_ep_tick(&np, 1, 0, 1, 0, 1175.0, 1200.0, 8000, &rem) == 0 && rem == 10, 35))) return rc;
  if ((rc = check(pux_next_ep_tick(&np, 1, 0, 0, 0, 1180.0, 1200.0, 13000, &rem) == 0 && rem == 5, 36))) return rc;
  if ((rc = check(pux_next_ep_tick(&np, 1, 0, 0, 0, 1185.0, 1200.0, 18000, &rem) == 1, 37))) return rc;
  /* Does not re-fire once completed/dismissed */
  if ((rc = check(pux_next_ep_tick(&np, 1, 0, 0, 1, 1200.0, 1200.0, 20000, &rem) == 0, 38))) return rc;

  /* Manual dismiss cancels for this episode */
  pux_next_ep_reset(&np);
  pux_next_ep_tick(&np, 1, 0, 0, 0, 1180.0, 1200.0, 1000, &rem);
  pux_next_ep_dismiss(&np);
  if ((rc = check(pux_next_ep_tick(&np, 1, 0, 0, 1, 1200.0, 1200.0, 15000, &rem) == 0 && !np.active, 39))) return rc;

  /* Ended triggers even for short video */
  pux_next_ep_reset(&np);
  if ((rc = check(pux_next_ep_tick(&np, 1, 0, 0, 1, 50.0, 50.0, 1000, &rem) == 0 && np.active && rem == 10, 40))) return rc;
  if ((rc = check(pux_next_ep_tick(&np, 1, 0, 0, 1, 50.0, 50.0, 11000, &rem) == 1, 41))) return rc;

  return 0;
}
