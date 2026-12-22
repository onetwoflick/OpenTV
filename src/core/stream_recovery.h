#ifndef OPENTV_STREAM_RECOVERY_H
#define OPENTV_STREAM_RECOVERY_H

#include "core/video.h"
#include <stdint.h>
#ifndef OPENTV_RECOVERY_FREESTANDING
#include <string.h>
#endif

/* Lightweight, bounded stream recovery + last-successful-stream memory for Live TV & VOD.
   Handles VID_ERROR, prolonged VID_LOADING/VID_BUFFERING, and frozen VOD playheads.
   Respects pauses and seeks, cancels cleanly on channel/stream change, and preserves VOD resume position. */

#define SR_LOADING_TIMEOUT_MS       12000u
#define SR_BUFFERING_TIMEOUT_MS     10000u
#define SR_VOD_LOADING_TIMEOUT_MS   30000u
#define SR_VOD_BUFFERING_TIMEOUT_MS 22000u
#define SR_VOD_FREEZE_MS            22000u
#define SR_HEALTHY_MS           2000u
#define SR_RETRY_BACKOFF_1_MS   1500u
#define SR_RETRY_BACKOFF_2_MS   3000u
#define SR_MAX_SAME_RETRIES     2
#define SR_MAX_TOTAL_ATTEMPTS   6
#define SR_MEM_SLOTS            32
#define SR_MEM_TTL_MS           600000u /* 10 minutes */

typedef enum {
  SR_NONE = 0,
  SR_HEALTHY,
  SR_RECONNECT,
  SR_NEXT_STREAM,
  SR_EXHAUSTED
} RecoveryAction;

typedef struct {
  int      isLive;
  int      nstreams;
  int      curStreamIdx;
  int      sameRetries;
  int      totalAttempts;
  int      exhausted;
  int      healthyReported;
  uint32_t failedMask;
  uint32_t stateSinceMs;
  int      lastState;
  uint32_t playingSinceMs;
  uint32_t lastAdvanceMs;
  double   lastPlayPos;
  double   lastGoodVodPos;
  double   lastBufEnd;
  uint32_t lastActionMs;
  int      waitingBackoff;
  uint32_t backoffMs;
} StreamRecovery;

typedef struct {
  uint64_t key;
  int      streamIdx;
  uint32_t savedMs;
  int      used;
} StreamMemEntry;

typedef struct {
  StreamMemEntry slots[SR_MEM_SLOTS];
  int            next;
} StreamMemory;

static inline uint64_t stream_mem_hash(const char *s, long id) {
  uint64_t h = 14695981039346656037ULL;
  if (s) {
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
      h ^= (uint64_t)(*p);
      h *= 1099511628211ULL;
    }
  }
  h ^= (uint64_t)(uint64_t)id;
  h *= 1099511628211ULL;
  return h ? h : 1ULL;
}

static inline void stream_mem_put(StreamMemory *m, uint64_t key, int streamIdx, uint32_t nowMs) {
  if (!m || key == 0 || streamIdx < 0) return;
  for (int i = 0; i < SR_MEM_SLOTS; i++) {
    if (m->slots[i].used && m->slots[i].key == key) {
      m->slots[i].streamIdx = streamIdx;
      m->slots[i].savedMs = nowMs;
      return;
    }
  }
  StreamMemEntry *e = &m->slots[m->next];
  e->key = key;
  e->streamIdx = streamIdx;
  e->savedMs = nowMs;
  e->used = 1;
  m->next = (m->next + 1) % SR_MEM_SLOTS;
}

static inline int stream_mem_get(const StreamMemory *m, uint64_t key, int nstreams, uint32_t nowMs) {
  if (!m || key == 0 || nstreams <= 1) return -1;
  for (int i = 0; i < SR_MEM_SLOTS; i++) {
    const StreamMemEntry *e = &m->slots[i];
    if (e->used && e->key == key) {
      if ((uint32_t)(nowMs - e->savedMs) > SR_MEM_TTL_MS) return -1;
      if (e->streamIdx >= 0 && e->streamIdx < nstreams) return e->streamIdx;
      return -1;
    }
  }
  return -1;
}

static inline void stream_mem_drop(StreamMemory *m, uint64_t key) {
  if (!m || key == 0) return;
  for (int i = 0; i < SR_MEM_SLOTS; i++) {
    if (m->slots[i].used && m->slots[i].key == key) {
      m->slots[i].used = 0;
      m->slots[i].key = 0;
    }
  }
}

static inline void recovery_reset(StreamRecovery *r, int isLive, int nstreams, int curStreamIdx, uint32_t nowMs) {
  if (!r) return;
  memset(r, 0, sizeof *r);
  r->isLive = isLive ? 1 : 0;
  r->nstreams = nstreams > 0 ? nstreams : 1;
  r->curStreamIdx = (curStreamIdx >= 0 && curStreamIdx < r->nstreams) ? curStreamIdx : 0;
  r->stateSinceMs = nowMs;
  r->playingSinceMs = 0;
  r->lastBufEnd = 0.0;
  r->lastAdvanceMs = nowMs;
  r->lastState = -1;
}

static inline void recovery_begin_attempt(StreamRecovery *r, int nextStreamIdx, uint32_t nowMs) {
  if (!r) return;
  if (nextStreamIdx >= 0 && nextStreamIdx < r->nstreams) {
    r->curStreamIdx = nextStreamIdx;
  }
  r->waitingBackoff = 0;
  r->backoffMs = 0;
  r->healthyReported = 0;
  r->playingSinceMs = 0;
  r->stateSinceMs = nowMs;
  r->lastAdvanceMs = nowMs;
  r->lastState = -1;
}

static inline int recovery_pick_untried(const StreamRecovery *r) {
  if (!r || r->nstreams <= 1) return -1;
  for (int step = 1; step < r->nstreams; step++) {
    int cand = (r->curStreamIdx + step) % r->nstreams;
    if (cand < 32 && !(r->failedMask & (1u << cand))) return cand;
  }
  return -1;
}

static inline RecoveryAction recovery_trigger(StreamRecovery *r, int immediateBackup,
                                              uint32_t nowMs, int *outStreamIdx) {
  if (outStreamIdx) *outStreamIdx = r->curStreamIdx;
  if (r->exhausted) return SR_NONE;

  if (r->totalAttempts >= SR_MAX_TOTAL_ATTEMPTS) {
    r->exhausted = 1;
    return SR_EXHAUSTED;
  }

  if (r->curStreamIdx >= 0 && r->curStreamIdx < 32) {
    r->failedMask |= (1u << r->curStreamIdx);
  }

  /* On multi-stream Live channels, prefer an untried backup immediately. */
  if (r->isLive && r->nstreams > 1) {
    int alt = recovery_pick_untried(r);
    if (alt >= 0) {
      r->totalAttempts++;
      r->sameRetries = 0;
      if (outStreamIdx) *outStreamIdx = alt;
      recovery_begin_attempt(r, alt, nowMs);
      return SR_NEXT_STREAM;
    }
    /* All backups tried once: allow bounded reconnects if budget remains. */
    if (!immediateBackup && r->sameRetries < SR_MAX_SAME_RETRIES) {
      r->sameRetries++;
      r->totalAttempts++;
      r->failedMask = 0;
      int next = (r->curStreamIdx + 1) % r->nstreams;
      if (outStreamIdx) *outStreamIdx = next;
      recovery_begin_attempt(r, next, nowMs);
      return SR_NEXT_STREAM;
    }
    r->exhausted = 1;
    return SR_EXHAUSTED;
  }

  /* Single-stream Live or VOD: bounded same-stream reconnects with backoff. */
  if (r->sameRetries < SR_MAX_SAME_RETRIES) {
    r->sameRetries++;
    r->totalAttempts++;
    if (outStreamIdx) *outStreamIdx = r->curStreamIdx;
    recovery_begin_attempt(r, r->curStreamIdx, nowMs);
    return SR_RECONNECT;
  }

  r->exhausted = 1;
  return SR_EXHAUSTED;
}

/* Record forward buffer progress so heavy 4K MKV downloads are never killed mid-load. */
static inline void recovery_note_buffer(StreamRecovery *r, double bufferedEndSec, uint32_t nowMs) {
  if (!r || r->isLive || r->exhausted) return;
  if (bufferedEndSec > r->lastBufEnd + 0.25) {
    r->lastBufEnd = bufferedEndSec;
    if (r->lastState == VID_LOADING || r->lastState == VID_BUFFERING) {
      r->stateSinceMs = nowMs;
    }
  }
}

/* Called each player_tick(). Returns the action the player should perform. */
static inline RecoveryAction recovery_tick(StreamRecovery *r, VidState state, double posSec,
                                           int seeking, uint32_t nowMs, int *outStreamIdx) {
  if (!r || r->exhausted) return SR_NONE;
  if (outStreamIdx) *outStreamIdx = r->curStreamIdx;

  /* Always respect pauses and active seeks: never false-trigger recovery. */
  if (state == VID_PAUSED || state == VID_IDLE || state == VID_ENDED || seeking) {
    r->stateSinceMs = nowMs;
    r->playingSinceMs = 0;
    r->lastAdvanceMs = nowMs;
    r->waitingBackoff = 0;
    r->lastState = (int)state;
    if (!r->isLive && posSec >= 1.0 && !seeking) r->lastGoodVodPos = posSec;
    return SR_NONE;
  }

  /* Waiting out retry backoff for VID_ERROR on a single stream. */
  if (r->waitingBackoff) {
    if (state != VID_ERROR) {
      r->waitingBackoff = 0;
    } else if ((uint32_t)(nowMs - r->lastActionMs) >= r->backoffMs) {
      r->waitingBackoff = 0;
      return recovery_trigger(r, 0, nowMs, outStreamIdx);
    } else {
      return SR_NONE;
    }
  }

  if (r->lastState != (int)state) {
    r->lastState = (int)state;
    r->stateSinceMs = nowMs;
    if (state == VID_PLAYING) {
      r->playingSinceMs = nowMs;
      r->lastAdvanceMs = nowMs;
      r->lastPlayPos = posSec;
    } else {
      r->playingSinceMs = 0;
    }
  }

  if (state == VID_PLAYING) {
    if (!r->isLive && posSec >= 1.0) r->lastGoodVodPos = posSec;

    if (posSec > r->lastPlayPos + 0.05) {
      r->lastPlayPos = posSec;
      r->lastAdvanceMs = nowMs;
    } else if (!r->isLive && (uint32_t)(nowMs - r->lastAdvanceMs) >= SR_VOD_FREEZE_MS) {
      /* Frozen VOD playhead while player claims VID_PLAYING. */
      return recovery_trigger(r, 0, nowMs, outStreamIdx);
    }

    int healthy = r->isLive
      ? ((uint32_t)(nowMs - r->playingSinceMs) >= SR_HEALTHY_MS)
      : ((uint32_t)(nowMs - r->playingSinceMs) >= SR_HEALTHY_MS && posSec > 0.5 &&
         (uint32_t)(nowMs - r->lastAdvanceMs) < SR_HEALTHY_MS);

    if (healthy && !r->healthyReported) {
      r->healthyReported = 1;
      r->sameRetries = 0;
      r->totalAttempts = 0;
      r->failedMask = 0;
      return SR_HEALTHY;
    }
    return SR_NONE;
  }

  if (state == VID_LOADING) {
    uint32_t lim = r->isLive ? SR_LOADING_TIMEOUT_MS : SR_VOD_LOADING_TIMEOUT_MS;
    if ((uint32_t)(nowMs - r->stateSinceMs) >= lim) {
      return recovery_trigger(r, 0, nowMs, outStreamIdx);
    }
    return SR_NONE;
  }

  if (state == VID_BUFFERING) {
    uint32_t lim = r->isLive ? SR_BUFFERING_TIMEOUT_MS : SR_VOD_BUFFERING_TIMEOUT_MS;
    if ((uint32_t)(nowMs - r->stateSinceMs) >= lim) {
      return recovery_trigger(r, 0, nowMs, outStreamIdx);
    }
    return SR_NONE;
  }

  if (state == VID_ERROR) {
    /* On multi-stream Live TV, switch immediately to an untried backup. */
    if (r->isLive && r->nstreams > 1 && recovery_pick_untried(r) >= 0) {
      return recovery_trigger(r, 1, nowMs, outStreamIdx);
    }
    /* Otherwise apply short backoff before reconnecting (prevents hammering dead servers). */
    if (r->sameRetries >= SR_MAX_SAME_RETRIES && !(r->isLive && r->nstreams > 1)) {
      r->exhausted = 1;
      return SR_EXHAUSTED;
    }
    if (r->totalAttempts >= SR_MAX_TOTAL_ATTEMPTS) {
      r->exhausted = 1;
      return SR_EXHAUSTED;
    }
    r->waitingBackoff = 1;
    r->lastActionMs = nowMs;
    r->backoffMs = (r->sameRetries == 0) ? SR_RETRY_BACKOFF_1_MS : SR_RETRY_BACKOFF_2_MS;
    return SR_NONE;
  }

  return SR_NONE;
}

#endif
