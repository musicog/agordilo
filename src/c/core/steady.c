#include "steady.h"

#include <string.h>

// Frequency ratios, 2^(cents / 1200), for the limits in steady.h.
// test/test_steady.c checks them against STEADY_CENTS, _FOLD_CENTS and _NEAR_CENTS.
#define RUN_RATIO 1.0116194f
#define FOLD_RATIO 1.0293022f
#define NEAR_RATIO 1.0905077f

void steady_init(SteadyPitch *s) {
  memset(s, 0, sizeof(*s));
}

void steady_resume(SteadyPitch *s) {
  s->count = 0;
  s->short_left = STEADY_SHORT_FOR;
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
    s->short_left = 0;
  }
  const bool after_gap = s->short_left > 0;
  if (after_gap) s->short_left--;
  if (!r->valid) {
    s->count = 0;
    return false;
  }
  if (s->count == STEADY_RUN) {
    memmove(s->run, s->run + 1, (STEADY_RUN - 1) * sizeof(s->run[0]));
    s->count--;
  }
  const float latest = fold_octave(r->raw_hz, s->held_hz);
  s->run[s->count++] = latest;
  const bool near = s->held_hz > 0.0f && within(latest, s->held_hz, NEAR_RATIO);
  const int need = after_gap && near ? STEADY_SHORT_RUN : STEADY_RUN;
  if (s->count < need) return false;

  const float *run = s->run + s->count - need;
  float lo = run[0], hi = run[0];
  for (int i = 1; i < need; i++) {
    if (run[i] < lo) lo = run[i];
    if (run[i] > hi) hi = run[i];
  }
  if (!within(lo, hi, RUN_RATIO)) return false;
  s->held_hz = pitch_median(s->run + s->count - PITCH_SMOOTH, PITCH_SMOOTH);
  *hz = s->held_hz;
  return true;
}
