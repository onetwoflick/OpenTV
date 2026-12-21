#ifndef OPENTV_CHECKPOINT_H
#define OPENTV_CHECKPOINT_H

#include "core/video.h"

typedef struct {
  uint32_t lastMs;
  double position;
  double duration;
  int completed;
} PlaybackCheckpoint;

/* Only commit confirmed positions. A paused player can seek without resuming.
   Unsigned elapsed time also works across the SDL tick counter wrap. */
static inline int checkpoint_due(PlaybackCheckpoint *c, uint32_t now, VidState state,
                                 double pos, double dur, int live, int seeking, int force) {
  if (live || seeking || !(pos >= 10.0)) return 0;
  if (state != VID_PLAYING && state != VID_PAUSED && state != VID_ENDED &&
      !(force && (state == VID_BUFFERING || state == VID_ERROR))) return 0;
  int complete = dur > 60.0 && pos > dur * 0.94;
  if (complete && c->completed) return 0;
  if (!force && state == VID_PLAYING && !complete && !c->completed &&
      now - c->lastMs < 30000u) return 0;
  if (pos == c->position && dur == c->duration) return 0;
  *c = (PlaybackCheckpoint){now, pos, dur, complete};
  return 1;
}
#endif
