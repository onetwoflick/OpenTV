#ifndef OPENTV_PLAYER_UX_H
#define OPENTV_PLAYER_UX_H

#include <stdint.h>
#ifndef OPENTV_PUX_FREESTANDING
#include <stdio.h>
#include <string.h>
#endif

/* Pure helpers for Beta 14 Player UX:
   - Accelerated seeking (10s -> 15s -> 30s -> 60s -> 120s on rapid/held repeats)
   - Optional sleep timer (Off, 15, 30, 45, 60, 90 min, wrap-safe)
   - Next-episode countdown state machine (10s countdown in final 30s or on ended)
   - Compact playback info formatting helpers */

#define PUX_SEEK_WINDOW_MS 450u
#define PUX_NEXT_EP_TRIGGER_SEC 30.0
#define PUX_NEXT_EP_MIN_DUR_SEC 120.0
#define PUX_NEXT_EP_COUNTDOWN_MS 10000u

typedef struct {
  int      dir;        /* -1 or +1, 0 when idle */
  int      streak;     /* consecutive repeats in same direction */
  uint32_t lastMs;
  int      lastStep;
} SeekAccel;

static inline int pux_seek_step_for_streak(int streak) {
  if (streak <= 1) return 10;
  if (streak == 2) return 15;
  if (streak <= 4) return 30;
  if (streak <= 6) return 60;
  return 120;
}

static inline void pux_seek_reset(SeekAccel *s) {
  if (!s) return;
  s->dir = 0;
  s->streak = 0;
  s->lastMs = 0;
  s->lastStep = 0;
}

/* Computes the next seek target (clamped to [0, dur] when dur > 0) and updates streak. */
static inline double pux_seek_compute(SeekAccel *s, int dir, double curPos, double dur,
                                      uint32_t nowMs, int *outStepSec) {
  int d = (dir < 0) ? -1 : 1;
  int step = 10;
  if (s) {
    if (s->dir == d && s->streak > 0 && (uint32_t)(nowMs - s->lastMs) <= PUX_SEEK_WINDOW_MS) {
      s->streak++;
    } else {
      s->dir = d;
      s->streak = 1;
    }
    s->lastMs = nowMs;
    step = pux_seek_step_for_streak(s->streak);
    s->lastStep = step;
  }
  if (outStepSec) *outStepSec = step * d;
  double target = curPos + (double)(step * d);
  if (target < 0.0) target = 0.0;
  if (dur > 0.5 && target > dur) target = dur;
  return target;
}

/* ---- Optional Sleep Timer ---- */
typedef struct {
  int      minutes;   /* 0 = off, else 15/30/45/60/90 */
  uint32_t startMs;
  uint32_t durationMs;
  int      active;
} SleepTimer;

static inline int pux_sleep_next_minutes(int curMin) {
  if (curMin <= 0) return 15;
  if (curMin < 30) return 30;
  if (curMin < 45) return 45;
  if (curMin < 60) return 60;
  if (curMin < 90) return 90;
  return 0;
}

static inline void pux_sleep_set(SleepTimer *t, int minutes, uint32_t nowMs) {
  if (!t) return;
  if (minutes <= 0) {
    t->minutes = 0;
    t->startMs = 0;
    t->durationMs = 0;
    t->active = 0;
    return;
  }
  t->minutes = minutes;
  t->startMs = nowMs;
  t->durationMs = (uint32_t)minutes * 60000u;
  t->active = 1;
}

static inline int pux_sleep_remaining_sec(const SleepTimer *t, uint32_t nowMs) {
  if (!t || !t->active) return 0;
  uint32_t elapsed = (uint32_t)(nowMs - t->startMs);
  if (elapsed >= t->durationMs) return 0;
  return (int)((t->durationMs - elapsed + 999u) / 1000u);
}

/* Returns 1 once when the sleep timer expires, then deactivates it. */
static inline int pux_sleep_tick(SleepTimer *t, uint32_t nowMs) {
  if (!t || !t->active) return 0;
  uint32_t elapsed = (uint32_t)(nowMs - t->startMs);
  if (elapsed >= t->durationMs) {
    t->active = 0;
    t->minutes = 0;
    t->startMs = 0;
    t->durationMs = 0;
    return 1;
  }
  return 0;
}

/* ---- Next Episode Countdown ---- */
typedef struct {
  int      active;
  int      dismissed;
  uint32_t startedMs;
} NextEpPrompt;

static inline void pux_next_ep_reset(NextEpPrompt *p) {
  if (!p) return;
  p->active = 0;
  p->dismissed = 0;
  p->startedMs = 0;
}

static inline void pux_next_ep_dismiss(NextEpPrompt *p) {
  if (!p) return;
  p->active = 0;
  p->dismissed = 1;
}

/* Returns 1 when auto-advance countdown completes and next episode should start. */
static inline int pux_next_ep_tick(NextEpPrompt *p, int hasNext, int isLive, int isPaused,
                                   int ended, double posSec, double durSec, uint32_t nowMs,
                                   int *outRemainSec) {
  if (outRemainSec) *outRemainSec = 0;
  if (!p || !hasNext || isLive || p->dismissed) {
    if (p) p->active = 0;
    return 0;
  }
  int shouldShow = ended || (durSec >= PUX_NEXT_EP_MIN_DUR_SEC &&
                             posSec > 0.0 &&
                             (durSec - posSec) <= PUX_NEXT_EP_TRIGGER_SEC);
  if (!shouldShow) {
    p->active = 0;
    return 0;
  }
  if (!p->active) {
    p->active = 1;
    p->startedMs = nowMs;
  }
  if (isPaused && !ended) {
    /* Hold countdown while paused so user isn't surprised */
    p->startedMs = nowMs;
    if (outRemainSec) *outRemainSec = (int)(PUX_NEXT_EP_COUNTDOWN_MS / 1000u);
    return 0;
  }
  uint32_t elapsed = (uint32_t)(nowMs - p->startedMs);
  if (elapsed >= PUX_NEXT_EP_COUNTDOWN_MS) {
    p->active = 0;
    p->dismissed = 1;
    return 1;
  }
  if (outRemainSec) {
    *outRemainSec = (int)((PUX_NEXT_EP_COUNTDOWN_MS - elapsed + 999u) / 1000u);
  }
  return 0;
}

#endif
