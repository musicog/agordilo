#include "retune.h"

#include <string.h>

#include "hint.h"

void retune_init(Retune *r, const Tuning *t) {
  memset(r, 0, sizeof(*r));
  r->to = t;
  memcpy(r->place, t->midi, sizeof(r->place));
}

void retune_begin(Retune *r, const Tuning *to) {
  r->to = to;
  memset(r->tuned, 0, sizeof(r->tuned));
  r->heard = r->active && r->heard;  // half way through another retune, the places are known
  r->active = true;
}

void retune_resume(Retune *r, const Tuning *to, const uint8_t *place) {
  retune_init(r, to);
  memcpy(r->place, place, sizeof(r->place));
  r->active = r->heard = !retune_arrived(r);
}

int retune_steps(const Retune *r, int string) {
  return r->to->midi[string] - r->place[string];
}

bool retune_arrived(const Retune *r) {
  for (int i = 0; i < r->to->num_strings; i++) {
    if (retune_steps(r, i) != 0) return false;
  }
  return true;
}

bool retune_checked(const Retune *r) {
  for (int i = 0; i < r->to->num_strings; i++) {
    if (!r->tuned[i]) return false;
  }
  return retune_arrived(r);
}

static float size(float x) {
  return x < 0.0f ? -x : x;
}

int retune_string(const Retune *r, float hz, float a4_hz, float *cents_out, bool *sure_out) {
  if (hz <= 0.0f) return -1;
  int best = -1;
  float best_away = 0.0f, best_cents = 0.0f, next_away = 1.0e6f;
  for (int i = 0; i < r->to->num_strings; i++) {
    const float cents = tuning_cents(hz, tuning_midi_to_hz((float)r->to->midi[i], a4_hz));
    const float start = -100.0f * (float)retune_steps(r, i);  // the old place, seen from the target
    const float lo = start < 0.0f ? start : 0.0f, hi = start > 0.0f ? start : 0.0f;
    const float away = cents < lo ? lo - cents : cents > hi ? cents - hi : 0.0f;
    if (best < 0 || away < best_away || (away <= best_away && size(cents) < size(best_cents))) {
      if (best >= 0) next_away = best_away;
      best = i;
      best_away = away;
      best_cents = cents;
    } else if (away < next_away) {
      next_away = away;
    }
  }
  if (cents_out) *cents_out = best_cents;
  if (sure_out) *sure_out = best_away <= RETUNE_NEAR_CENTS || next_away - best_away >= RETUNE_CLEAR_CENTS;
  return best;
}

bool retune_reading(Retune *r, int string, float cents) {
  r->heard = true;
  const float off = size(cents);
  if (off > HINT_IN_TUNE_CENTS) {
    // The same margins as for the vibrations: a reading that wavers changes nothing.
    if (off <= HINT_LEAVE_CENTS || !r->tuned[string]) return false;
    r->tuned[string] = false;
    return true;
  }
  if (r->tuned[string]) return false;
  const bool before = retune_arrived(r);
  r->place[string] = r->to->midi[string];
  if (!before && retune_arrived(r)) memset(r->tuned, 0, sizeof(r->tuned));
  r->tuned[string] = true;
  return true;
}
