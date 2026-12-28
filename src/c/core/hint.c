#include "hint.h"

#define FRAMES(ms) (((ms) + HINT_FRAME_MS - 1) / HINT_FRAME_MS)

// Chosen on the wrist, in a blind quiz with the watch hand turning a peg. Pulses under
// 80 ms could not be felt that way. A single long and short was shorter, but its short
// pulse got lost, and then it felt like "in tune".
const HintPattern g_hint_patterns[HINT_KINDS] = {
  [HINT_HIGHER] = { 7, { 80, 80, 80, 80, 80, 80, 80 } },
  [HINT_LOWER] = { 7, { 320, 80, 80, 80, 320, 80, 80 } },
  [HINT_FAR_HIGHER] = { 7, { 80, 240, 80, 240, 80, 240, 80 } },
  [HINT_FAR_LOWER] = { 7, { 320, 240, 80, 240, 320, 240, 80 } },
  [HINT_IN_TUNE] = { 1, { 1000 } },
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

static Hint decide(HintState *h, int string, float cents, bool sure) {
  if (string != h->string) {
    h->told = false;
    h->string = string;
  }
  const float off = cents < 0.0f ? -cents : cents;
  if (h->told && off <= HINT_LEAVE_CENTS) return HINT_NONE;
  h->told = off <= HINT_IN_TUNE_CENTS;
  if (h->told) return HINT_IN_TUNE;
  if (!sure) return HINT_NONE;
  if (off > HINT_FAR_CENTS) return cents < 0.0f ? HINT_FAR_HIGHER : HINT_FAR_LOWER;
  return cents < 0.0f ? HINT_HIGHER : HINT_LOWER;
}

Hint hint_next(HintState *h, int string, float cents, bool sure) {
  if (h->rest > 0) return HINT_NONE;
  const Hint hint = decide(h, string, cents, sure);
  if (hint == HINT_NONE) return hint;
  const HintPattern *p = &g_hint_patterns[hint];
  int ms = 0;
  for (int i = 0; i < p->num_segments; i++) ms += (int)p->segments[i];
  h->deaf = FRAMES(ms + HINT_TAIL_MS);
  h->resume = true;
  h->rest = FRAMES(ms + HINT_GAP_MS);
  return hint;
}
