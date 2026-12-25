#include "steady.h"

#include <string.h>

// Frequency ratios, 2^(cents / 1200), for the limits in steady.h.
// test/test_steady.c checks them against STEADY_CENTS and STEADY_FOLD_CENTS.
#define RUN_RATIO 1.0116194f
#define FOLD_RATIO 1.0293022f

void steady_init(SteadyPitch *s) {
  memset(s, 0, sizeof(*s));
}

static bool within(float a, float b, float ratio) {
  return a <= b * ratio && b <= a * ratio;
}

static float fold_octave(float hz, float held_hz) {
  if (held_hz > 0.0f) {
    if (within(2.0f * hz, held_hz, FOLD_RATIO)) return 2.0f * hz;
    if (within(0.5f * hz, held_hz, FOLD_RATIO)) return 0.5f * hz;
  }
  return hz;
}

bool steady_add(SteadyPitch *s, const PitchResult *r, float *hz) {
  if (r->onset) {  // a new pluck may be another string
    s->count = 0;
    s->held_hz = 0.0f;
  }
  if (!r->valid) {
    s->count = 0;
    return false;
  }
  if (s->count == STEADY_RUN) {
    memmove(s->run, s->run + 1, (STEADY_RUN - 1) * sizeof(s->run[0]));
    s->count--;
  }
  s->run[s->count++] = fold_octave(r->raw_hz, s->held_hz);
  if (s->count < STEADY_RUN) return false;

  float lo = s->run[0], hi = s->run[0];
  for (int i = 1; i < STEADY_RUN; i++) {
    if (s->run[i] < lo) lo = s->run[i];
    if (s->run[i] > hi) hi = s->run[i];
  }
  if (!within(lo, hi, RUN_RATIO)) return false;
  s->held_hz = pitch_median(s->run + STEADY_RUN - PITCH_SMOOTH, PITCH_SMOOTH);
  *hz = s->held_hz;
  return true;
}
