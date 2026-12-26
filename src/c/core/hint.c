#include "hint.h"

#define FRAMES(ms) (((ms) + HINT_FRAME_MS - 1) / HINT_FRAME_MS)

// The far patterns and "in tune" were chosen on the wrist, in a blind quiz with the
// watch hand turning a peg. Pulses under 80 ms could not be felt that way.
const HintPattern g_hint_patterns[HINT_KINDS] = {
  [HINT_HIGHER] = { 3, { 80, 120, 80 } },
  [HINT_LOWER] = { 1, { 320 } },
  [HINT_FAR_HIGHER] = { 5, { 80, 120, 80, 120, 80 } },
  [HINT_FAR_LOWER] = { 3, { 320, 120, 320 } },
  [HINT_IN_TUNE] = { 21, { 80, 60, 80, 60, 80, 60, 80, 60, 80, 60, 80,
                           60, 80, 60, 80, 60, 80, 60, 80, 60, 80 } },
};

void hint_init(HintState *h) {
  h->told = false;
  h->string = -1;
  h->deaf = 0;
  h->resume = false;
  h->rest = 0;
}

HintEar hint_listen(HintState *h) {
  if (h->rest > 0) h->rest--;
  if (h->deaf > 0) {
    h->deaf--;
    return HINT_IGNORE;
  }
  if (h->resume) {
    h->resume = false;
    return HINT_RESUME;
  }
  return HINT_HEAR;
}

void hint_rest(HintState *h, int ms) {
  const int frames = FRAMES(ms);
  if (h->rest < frames) h->rest = frames;
}

void hint_pluck(HintState *h) {
  h->told = false;
  hint_rest(h, HINT_PLUCK_MS);
}

void hint_cancel(HintState *h) {
  const int tail = FRAMES(HINT_TAIL_MS);
  if (h->deaf > tail) h->deaf = tail;
}

void hint_forget(HintState *h) {
  h->told = false;
  h->string = -1;
}

int hint_limit(const Tuning *t, int string, bool sharp) {
  const int semitones = tuning_farthest(t, string, sharp);
  const int move = semitones > 0 ? 100 * semitones + HINT_MOVE_CENTS : 0;
  return move > HINT_MAX_CENTS ? move : HINT_MAX_CENTS;
}

static Hint decide(HintState *h, const Tuning *t, int string, float cents) {
  if (string != h->string) {
    h->told = false;
    h->string = string;
  }
  const float off = cents < 0.0f ? -cents : cents;
  if (h->told && off <= HINT_LEAVE_CENTS) return HINT_NONE;
  h->told = off <= HINT_IN_TUNE_CENTS;
  if (h->told) return HINT_IN_TUNE;
  if (off > (float)hint_limit(t, string, cents > 0.0f)) return HINT_NONE;
  if (off > HINT_FAR_CENTS) return cents < 0.0f ? HINT_FAR_HIGHER : HINT_FAR_LOWER;
  return cents < 0.0f ? HINT_HIGHER : HINT_LOWER;
}

Hint hint_next(HintState *h, const Tuning *t, int string, float cents) {
  if (h->rest > 0) return HINT_NONE;
  const Hint hint = decide(h, t, string, cents);
  if (hint == HINT_NONE) return hint;
  const HintPattern *p = &g_hint_patterns[hint];
  int ms = 0;
  for (int i = 0; i < p->num_segments; i++) ms += (int)p->segments[i];
  h->deaf = FRAMES(ms + HINT_TAIL_MS);
  h->resume = true;
  h->rest = FRAMES(ms + HINT_GAP_MS);
  return hint;
}
