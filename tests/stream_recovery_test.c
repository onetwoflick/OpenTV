#include <stddef.h>
#include <stdint.h>

void *memset(void *dst, int c, size_t n) {
  unsigned char *p = (unsigned char *)dst;
  while (n--) *p++ = (unsigned char)c;
  return dst;
}

#include "core/stream_recovery.h"

static int check(int cond, int code) { return cond ? 0 : code; }

int run_recovery_tests(void) {
  StreamRecovery r;
  StreamMemory m;
  memset(&m, 0, sizeof m);
  int next = -1;
  int rc = 0;

  /* 1. Pause respected: 60s paused never triggers recovery */
  recovery_reset(&r, 0, 1, 0, 1000);
  if ((rc = check(recovery_tick(&r, VID_PAUSED, 120.0, 0, 1000, &next) == SR_NONE, 1))) return rc;
  if ((rc = check(recovery_tick(&r, VID_PAUSED, 120.0, 0, 61000, &next) == SR_NONE, 2))) return rc;
  if ((rc = check(r.lastGoodVodPos == 120.0, 3))) return rc;

  /* 2. Active seek respected: 60s seeking in buffering never triggers recovery */
  recovery_reset(&r, 0, 1, 0, 1000);
  if ((rc = check(recovery_tick(&r, VID_BUFFERING, 45.0, 1, 1000, &next) == SR_NONE, 4))) return rc;
  if ((rc = check(recovery_tick(&r, VID_BUFFERING, 45.0, 1, 61000, &next) == SR_NONE, 5))) return rc;

  /* 3. Prolonged VID_LOADING triggers at 12000ms */
  recovery_reset(&r, 1, 1, 0, 1000);
  if ((rc = check(recovery_tick(&r, VID_LOADING, 0.0, 0, 1000, &next) == SR_NONE, 6))) return rc;
  if ((rc = check(recovery_tick(&r, VID_LOADING, 0.0, 0, 12999, &next) == SR_NONE, 7))) return rc;
  if ((rc = check(recovery_tick(&r, VID_LOADING, 0.0, 0, 13000, &next) == SR_RECONNECT, 8))) return rc;

  /* 4. Prolonged VID_BUFFERING triggers at 10000ms */
  recovery_reset(&r, 1, 1, 0, 1000);
  if ((rc = check(recovery_tick(&r, VID_BUFFERING, 0.0, 0, 1000, &next) == SR_NONE, 9))) return rc;
  if ((rc = check(recovery_tick(&r, VID_BUFFERING, 0.0, 0, 10999, &next) == SR_NONE, 10))) return rc;
  if ((rc = check(recovery_tick(&r, VID_BUFFERING, 0.0, 0, 11000, &next) == SR_RECONNECT, 11))) return rc;

  /* 5. Multi-stream Live VID_ERROR switches immediately across untried backups (wrap 2 -> 0 -> 1) then exhausts */
  recovery_reset(&r, 1, 3, 2, 1000);
  if ((rc = check(recovery_tick(&r, VID_ERROR, 0.0, 0, 1000, &next) == SR_NEXT_STREAM && next == 0, 12))) return rc;
  if ((rc = check(recovery_tick(&r, VID_ERROR, 0.0, 0, 1100, &next) == SR_NEXT_STREAM && next == 1, 13))) return rc;
  /* All 3 tried: next VID_ERROR enters backoff then exhausts (no infinite loop) */
  if ((rc = check(recovery_tick(&r, VID_ERROR, 0.0, 0, 1200, &next) == SR_NONE, 14))) return rc;
  if ((rc = check(recovery_tick(&r, VID_ERROR, 0.0, 0, 2700, &next) == SR_NEXT_STREAM, 15))) return rc;
  int safety = 0, exhausted = 0;
  uint32_t t = 3000;
  while (safety++ < 20) {
    RecoveryAction a = recovery_tick(&r, VID_ERROR, 0.0, 0, t, &next);
    if (a == SR_EXHAUSTED) { exhausted = 1; break; }
    t += 5000;
  }
  if ((rc = check(exhausted == 1, 16))) return rc;

  /* 6. Single-stream VOD VID_ERROR: backoff 1.5s, retry #1, backoff 3s, retry #2, then SR_EXHAUSTED */
  recovery_reset(&r, 0, 1, 0, 1000);
  r.lastGoodVodPos = 300.0;
  if ((rc = check(recovery_tick(&r, VID_ERROR, 300.0, 0, 1000, &next) == SR_NONE, 17))) return rc;
  if ((rc = check(recovery_tick(&r, VID_ERROR, 300.0, 0, 2499, &next) == SR_NONE, 18))) return rc;
  if ((rc = check(recovery_tick(&r, VID_ERROR, 300.0, 0, 2500, &next) == SR_RECONNECT, 19))) return rc;
  if ((rc = check(r.lastGoodVodPos == 300.0, 20))) return rc;
  if ((rc = check(recovery_tick(&r, VID_ERROR, 0.0, 0, 2600, &next) == SR_NONE, 21))) return rc;
  if ((rc = check(recovery_tick(&r, VID_ERROR, 0.0, 0, 5599, &next) == SR_NONE, 22))) return rc;
  if ((rc = check(recovery_tick(&r, VID_ERROR, 0.0, 0, 5600, &next) == SR_RECONNECT, 23))) return rc;
  if ((rc = check(recovery_tick(&r, VID_ERROR, 0.0, 0, 5700, &next) == SR_EXHAUSTED, 24))) return rc;

  /* 7. Frozen VOD playhead triggers reconnect after 22s and preserves position */
  recovery_reset(&r, 0, 1, 0, 1000);
  if ((rc = check(recovery_tick(&r, VID_PLAYING, 250.0, 0, 1000, &next) == SR_NONE, 25))) return rc;
  if ((rc = check(recovery_tick(&r, VID_PLAYING, 250.0, 0, 22999, &next) == SR_NONE, 26))) return rc;
  if ((rc = check(recovery_tick(&r, VID_PLAYING, 250.0, 0, 23000, &next) == SR_RECONNECT, 27))) return rc;
  if ((rc = check(r.lastGoodVodPos == 250.0, 28))) return rc;

  /* 8. Live TV non-advancing pos during VID_PLAYING does NOT false-trigger stall, reports SR_HEALTHY at 2s */
  recovery_reset(&r, 1, 2, 1, 1000);
  if ((rc = check(recovery_tick(&r, VID_PLAYING, 0.0, 0, 1000, &next) == SR_NONE, 29))) return rc;
  if ((rc = check(recovery_tick(&r, VID_PLAYING, 0.0, 0, 3000, &next) == SR_HEALTHY, 30))) return rc;
  if ((rc = check(recovery_tick(&r, VID_PLAYING, 0.0, 0, 60000, &next) == SR_NONE, 31))) return rc;

  /* 9. Healthy playback resets retry count and failedMask */
  recovery_reset(&r, 1, 2, 0, 1000);
  if ((rc = check(recovery_tick(&r, VID_ERROR, 0.0, 0, 1000, &next) == SR_NEXT_STREAM && next == 1, 32))) return rc;
  if ((rc = check(recovery_tick(&r, VID_PLAYING, 0.0, 0, 2000, &next) == SR_NONE, 33))) return rc;
  if ((rc = check(recovery_tick(&r, VID_PLAYING, 0.0, 0, 4000, &next) == SR_HEALTHY, 34))) return rc;
  if ((rc = check(r.sameRetries == 0 && r.totalAttempts == 0 && r.failedMask == 0, 35))) return rc;

  /* 10. Channel change cancel clears backoff and state cleanly */
  recovery_reset(&r, 1, 1, 0, 1000);
  recovery_tick(&r, VID_ERROR, 0.0, 0, 1000, &next);
  if ((rc = check(r.waitingBackoff == 1, 36))) return rc;
  recovery_reset(&r, 1, 3, 0, 1500);
  if ((rc = check(r.waitingBackoff == 0 && r.totalAttempts == 0 && r.nstreams == 3, 37))) return rc;

  /* 11. Last successful stream memory: store, fetch, TTL expiry, wraparound, drop, and ring wrap */
  uint64_t k = stream_mem_hash("NBA TV", 42);
  stream_mem_put(&m, k, 2, 1000);
  if ((rc = check(stream_mem_get(&m, k, 3, 5000) == 2, 38))) return rc;
  if ((rc = check(stream_mem_get(&m, k, 2, 5000) == -1, 39))) return rc; /* out of range */
  if ((rc = check(stream_mem_get(&m, k, 3, 1000 + SR_MEM_TTL_MS + 1) == -1, 40))) return rc; /* expired */
  stream_mem_put(&m, k, 1, 0xFFFFF000u);
  if ((rc = check(stream_mem_get(&m, k, 3, 1000u) == 1, 41))) return rc; /* wraparound valid */
  stream_mem_drop(&m, k);
  if ((rc = check(stream_mem_get(&m, k, 3, 1000u) == -1, 42))) return rc;

  /* Ring wrap: insert 40 unique keys; newest stays, oldest overwritten */
  for (int i = 0; i < 40; i++) stream_mem_put(&m, stream_mem_hash("CH", 100 + i), i % 3, 1000);
  if ((rc = check(stream_mem_get(&m, stream_mem_hash("CH", 139), 3, 1000) == (39 % 3), 43))) return rc;
  if ((rc = check(stream_mem_get(&m, stream_mem_hash("CH", 100), 3, 1000) == -1, 44))) return rc;

  /* 12. VOD 4K MKV grace period: 30s loading + active buffer progress prevents premature reconnect */
  recovery_reset(&r, 0, 1, 0, 1000);
  if ((rc = check(recovery_tick(&r, VID_LOADING, 0.0, 0, 1000, &next) == SR_NONE, 45))) return rc;
  if ((rc = check(recovery_tick(&r, VID_LOADING, 0.0, 0, 25000, &next) == SR_NONE, 46))) return rc;
  recovery_note_buffer(&r, 4.5, 25000);
  if ((rc = check(recovery_tick(&r, VID_LOADING, 0.0, 0, 50000, &next) == SR_NONE, 47))) return rc;
  if ((rc = check(recovery_tick(&r, VID_LOADING, 0.0, 0, 56000, &next) == SR_RECONNECT, 48))) return rc;

  return 0;
}
