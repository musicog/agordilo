// The banjo's neck, seen from the front, with the change of each string beside its peg.
// For round 260 x 260 screens (Pebble Round 2).
#pragma once

#include <pebble.h>

#include "core/tuning.h"

#ifdef PBL_ROUND

typedef struct {
  const char *title;
  const Tuning *tuning;  // the target
  const uint8_t *place;  // the note each string is at now
  const bool *tuned;     // the strings to show in green; NULL for none
  int active;            // the string being heard, -1 for none
  bool listening;        // the system's microphone indicator fills the body; if not, it is white

  // The text at the lower right. A number goes above `say`, which may be two lines.
  const char *number, *say, *foot;  // number and foot may be NULL
  GColor say_color;
  int dot, num_dots;  // which card this is; no dots if num_dots is 0
} NeckView;

void neck_draw(GContext *ctx, const NeckView *v);

#endif
