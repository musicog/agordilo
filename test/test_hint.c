#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "hint.h"
#include "pitch.h"
#include "steady.h"
#include "synth.h"
#include "tuning.h"

#define FRAME 320
#define N_SAMPLES ((size_t)(3.0 * SYNTH_RATE))
#define MAX_HINTS 16

extern int g_verbose;

static double shift(double hz, double cents) { return hz * pow(2.0, cents / 1200.0); }

// The hint for a string this far off.
static Hint expected(double cents) {
  const double off = fabs(cents);
  if (off <= HINT_IN_TUNE_CENTS) return HINT_IN_TUNE;
  if (off > HINT_FAR_CENTS) return cents < 0 ? HINT_FAR_HIGHER : HINT_FAR_LOWER;
  return cents < 0 ? HINT_HIGHER : HINT_LOWER;
}

static int pattern_ms(Hint k) {
  int ms = 0;
  for (int i = 0; i < g_hint_patterns[k].num_segments; i++) ms += (int)g_hint_patterns[k].segments[i];
  return ms;
}

// Lets the frames of a hint and the rest after it go by; returns the number ignored.
static int sit_out(HintState *h) {
  int ignored = 0, resumed = 0;
  while (h->rest > 0) {
    const HintEar e = hint_listen(h);
    ignored += e == HINT_IGNORE;
    resumed += e == HINT_RESUME;
  }
  CHECK(resumed == (ignored > 0), "%d ignored, %d resumed", ignored, resumed);
  return ignored;
}

static Hint say(HintState *h, int string, double cents) {
  const Hint k = hint_next(h, &g_tunings[0], string, (float)cents);
  if (k != HINT_NONE) sit_out(h);
  return k;
}

static void test_rules(void) {
  HintState h;
  hint_init(&h);
  CHECK(say(&h, 2, -20) == HINT_HIGHER && say(&h, 2, -20) == HINT_HIGHER, "flat, repeated");
  CHECK(say(&h, 2, 20) == HINT_LOWER, "sharp");
  CHECK(say(&h, 2, -HINT_MAX_CENTS - 1) == HINT_NONE && say(&h, 2, HINT_MAX_CENTS + 1) == HINT_NONE, "too far off");
  CHECK(say(&h, 2, -HINT_MAX_CENTS + 1) == HINT_FAR_HIGHER, "just near enough");
  CHECK(say(&h, 2, -HINT_FAR_CENTS - 1) == HINT_FAR_HIGHER && say(&h, 2, -HINT_FAR_CENTS + 1) == HINT_HIGHER, "far and near, flat");
  CHECK(say(&h, 2, HINT_FAR_CENTS + 1) == HINT_FAR_LOWER && say(&h, 2, HINT_FAR_CENTS - 1) == HINT_LOWER, "far and near, sharp");
  CHECK(say(&h, 2, -HINT_IN_TUNE_CENTS - 0.1) == HINT_HIGHER, "just outside the zone");
  CHECK(say(&h, 2, HINT_IN_TUNE_CENTS - 0.1) == HINT_IN_TUNE, "in tune");
  CHECK(say(&h, 2, 0) == HINT_NONE, "said once");
  CHECK(say(&h, 2, HINT_LEAVE_CENTS - 0.1) == HINT_NONE, "a reading that wavers");
  CHECK(say(&h, 2, HINT_LEAVE_CENTS + 0.1) == HINT_LOWER, "has left the zone");
  CHECK(say(&h, 2, 0) == HINT_IN_TUNE, "back in tune");
  CHECK(say(&h, 3, 0) == HINT_IN_TUNE, "another string");
  hint_pluck(&h);
  CHECK(hint_next(&h, &g_tunings[0], 3, 0) == HINT_NONE, "too soon after the pluck");
  sit_out(&h);
  CHECK(say(&h, 3, 0) == HINT_IN_TUNE, "again after a new pluck");
  CHECK(say(&h, 3, 0) == HINT_NONE, "said once more");
  hint_forget(&h);
  CHECK(say(&h, 3, 0) == HINT_IN_TUNE, "again after a change of tuning");
}

// Without its last pulse, a far pattern must be the near one of the same direction.
static void test_missed_pulse(void) {
  static const Hint pairs[2][2] = { { HINT_FAR_HIGHER, HINT_HIGHER }, { HINT_FAR_LOWER, HINT_LOWER } };
  for (int i = 0; i < 2; i++) {
    const HintPattern *far = &g_hint_patterns[pairs[i][0]], *near = &g_hint_patterns[pairs[i][1]];
    CHECK(far->num_segments == near->num_segments + 2 &&
          memcmp(far->segments, near->segments, near->num_segments * sizeof(near->segments[0])) == 0,
          "far pattern %d is not the near one and a pulse", i);
  }
}

static void test_timing(void) {
  static const float cents[HINT_KINDS] = {
    [HINT_HIGHER] = -20, [HINT_LOWER] = 20, [HINT_FAR_HIGHER] = -70, [HINT_FAR_LOWER] = 70, [HINT_IN_TUNE] = 0 };
  for (int k = HINT_HIGHER; k < HINT_KINDS; k++) {
    const HintPattern *p = &g_hint_patterns[k];
    CHECK((p->num_segments & 1) && p->num_segments <= HINT_MAX_SEGMENTS, "pattern %d ends on a pulse", k);
    HintState h;
    hint_init(&h);
    CHECK(hint_next(&h, &g_tunings[0], 0, cents[k]) == (Hint)k, "pattern %d", k);
    CHECK(hint_next(&h, &g_tunings[0], 0, -20.0f) == HINT_NONE, "one at a time");
    const int ms = HINT_FRAME_MS * sit_out(&h);
    CHECK(ms >= pattern_ms(k) + HINT_TAIL_MS && ms < pattern_ms(k) + HINT_TAIL_MS + HINT_FRAME_MS,
          "pattern %d of %d ms: %d ms ignored", k, pattern_ms(k), ms);
  }
  HintState h;
  hint_init(&h);
  hint_next(&h, &g_tunings[0], 0, 0.0f);
  hint_cancel(&h);
  int ignored = 0;
  while (hint_listen(&h) == HINT_IGNORE) ignored++;
  CHECK(ignored * HINT_FRAME_MS == HINT_TAIL_MS, "cut short: %d frames ignored", ignored);
}

// The motor in the watch's microphone, as recorded on a Pebble Round 2: a B3 at
// -33 dBFS that takes some 100 ms to fade below -60 dBFS after each pulse.
static void buzz_add(int16_t *sig, size_t n, size_t at, Hint k) {
  const double level = 32768.0 * pow(10.0, -33.0 / 20.0) * sqrt(2.0);
  const HintPattern *p = &g_hint_patterns[k];
  double env = 0.0;
  size_t i = at + SYNTH_RATE / 100;
  for (int s = 0; s <= p->num_segments; s++) {
    const bool on = s < p->num_segments && !(s & 1);
    const size_t len = (size_t)(s < p->num_segments ? p->segments[s] : 400) * SYNTH_RATE / 1000;
    for (size_t j = 0; j < len && i < n; j++, i++) {
      env += ((on ? 1.0 : 0.0) - env) / (SYNTH_RATE * (on ? 0.010 : 0.032));
      const double ph = 2.0 * M_PI * 246.5 * (double)i / SYNTH_RATE;
      sig[i] = (int16_t)lrint(fmax(-32768.0, fmin(32767.0, sig[i] + level * env * (sin(ph) + 0.3 * sin(2 * ph)))));
    }
  }
}

typedef struct {
  int hints, onsets, readings;
  Hint hint[MAX_HINTS];
  double hint_s[MAX_HINTS];
  float last_hz;
  double worst_cents;    // of the readings, against true_hz
  double worst_wait_s;   // from the end of a pattern to the next reading
} Loop;

// The app's loop, in tuning `t`: detector, steady check and hints, with every buzz fed back into
// the microphone. protect = false leaves out the ignoring, to show that it matters.
// second, if given, is plucked in the middle of buzz number `during`.
static Loop loop(const Tuning *t, const Pluck *p, double true_hz, bool protect, const Pluck *second, int during) {
  int16_t *sig = calloc(N_SAMPLES, sizeof(int16_t));
  synth_pluck_add(p, sig, N_SAMPLES);
  PitchConfig cfg;
  pitch_default_config(&cfg);
  PitchDetector *d = malloc(sizeof(*d));
  pitch_init(d, &cfg);
  SteadyPitch s;
  steady_init(&s);
  HintState h;
  hint_init(&h);
  Loop r;
  memset(&r, 0, sizeof(r));
  double buzz_end = -1.0;
  for (size_t i = 0; i + FRAME <= N_SAMPLES; i += FRAME) {
    const HintEar e = hint_listen(&h);
    if (protect && e == HINT_IGNORE) continue;
    if (protect && e == HINT_RESUME) {
      pitch_resume(d);
      steady_resume(&s);
    }
    PitchResult res;
    if (pitch_process(d, sig + i, FRAME, &res) == 0) continue;
    const double now = (double)(i + FRAME) / SYNTH_RATE;
    if (res.onset) {
      r.onsets++;
      hint_pluck(&h);
    }
    float hz, cents;
    if (!steady_add(&s, &res, &hz)) continue;
    r.readings++;
    r.last_hz = hz;
    r.worst_cents = fmax(r.worst_cents, fabs(1200.0 * log2(hz / true_hz)));
    if (buzz_end > 0.0) r.worst_wait_s = fmax(r.worst_wait_s, now - buzz_end);
    buzz_end = -1.0;
    const int string = tuning_nearest_string(t, hz, TUNING_DEFAULT_A4_HZ, &cents);
    const Hint k = hint_next(&h, t, string, cents);
    if (k == HINT_NONE) continue;
    buzz_add(sig, N_SAMPLES, i + FRAME, k);
    buzz_end = now + pattern_ms(k) / 1000.0;
    if (second && r.hints == during) {
      Pluck q = *second;
      q.start_s = now + pattern_ms(k) / 2000.0;
      synth_pluck_add(&q, sig, N_SAMPLES);
    }
    if (r.hints < MAX_HINTS) {
      r.hint[r.hints] = k;
      r.hint_s[r.hints++] = now;
    }
  }
  free(d);
  free(sig);
  return r;
}

static void pluck(Pluck *p, double hz, uint32_t seed) {
  synth_default(p, hz);
  p->peak = 2500;  // like the recordings: about -30 dBFS at first
  p->seed = seed;
}

static void test_plucks_with_buzzes(const Tuning *t) {
  double strings[5];
  for (int i = 0; i < 5; i++) strings[i] = tuning_midi_to_hz(t->midi[i], TUNING_DEFAULT_A4_HZ);
  static const double offs[] = { -60, -25, -10, 0, 10, 25, 60 };
  double worst = 0.0, wait = 0.0, first = 0.0;
  int fewest = MAX_HINTS;
  for (int i = 0; i < 5; i++) {
    for (int j = 0; j < 7; j++) {
      const double hz = shift(strings[i], offs[j]);
      Pluck p;
      pluck(&p, hz, (uint32_t)(10 * i + j + 1));
      const Loop r = loop(t, &p, hz, true, NULL, 0);
      const Hint want = expected(offs[j]);
      int wrong = 0;
      for (int k = 0; k < r.hints; k++) wrong += r.hint[k] != want;
      CHECK(wrong == 0, "%.1f Hz %+.0f c: %d of %d hints wrong", strings[i], offs[j], wrong, r.hints);
      CHECK(want == HINT_IN_TUNE ? r.hints == 1 : r.hints >= 2, "%.1f Hz %+.0f c: %d hints", strings[i], offs[j], r.hints);
      CHECK(r.onsets == 1, "%.1f Hz %+.0f c: %d plucks heard", strings[i], offs[j], r.onsets);
      CHECK(r.worst_cents < 4.0, "%.1f Hz %+.0f c: %.2f cents", strings[i], offs[j], r.worst_cents);
      CHECK(r.worst_wait_s < 0.4, "%.1f Hz %+.0f c: next reading after %.0f ms", strings[i], offs[j], 1000 * r.worst_wait_s);
      for (int k = 1; k < r.hints; k++) {
        const double rest = r.hint_s[k] - r.hint_s[k - 1] - pattern_ms(r.hint[k - 1]) / 1000.0;
        CHECK(rest > HINT_GAP_MS / 1000.0 - 0.001, "%.1f Hz %+.0f c: patterns %.0f ms apart", strings[i], offs[j], 1000 * rest);
      }
      worst = fmax(worst, r.worst_cents);
      wait = fmax(wait, r.worst_wait_s);
      if (r.hints) first = fmax(first, r.hint_s[0] - p.start_s);
      if (want != HINT_IN_TUNE && r.hints < fewest) fewest = r.hints;
    }
  }
  if (g_verbose) {
    printf("  %s, plucks with buzzes: worst %.2f cents, next reading at most %.0f ms after a buzz,\n"
           "    first hint at most %.0f ms after the pluck, at least %d hints in 3 s\n",
           t->name, worst, 1000 * wait, 1000 * first, fewest);
  }
}

// Without the ignoring, the motor's B3 gets through: the test would notice.
static void test_unprotected(void) {
  Pluck p;
  pluck(&p, shift(146.83, -25), 3);
  const Loop r = loop(&g_tunings[0], &p, p.f0, false, NULL, 0);
  CHECK(r.onsets > 1 || r.worst_cents > 50.0, "unprotected: %d plucks heard, %.0f cents", r.onsets, r.worst_cents);
}

// Another string, plucked while the watch buzzes. An octave apart is the hard
// case: the held octave of the first string must not swallow the second.
// The recorded banjo strings lose 15-25 dB in the first half second, so by the
// second buzz a new pluck stands out from the old string. During the first buzz
// it may not, and the string's name can then be an octave off. The cents are the
// same either way, so the hints must be right in both cases.
// Two strings that are not an octave apart and ring about equally loud, the second
// some 0.6 s after the first, can give a wrong direction. That takes strings that fade
// more slowly than the recorded ones, so that case has their decay here.
static void test_pluck_during_buzz(void) {
  static const double pairs[][2] = {
    { 146.83, 293.66 }, { 293.66, 146.83 }, { 196.00, 392.00 }, { 392.00, 196.00 }, { 146.83, 196.00 },
  };
  for (int i = 0; i < 5; i++) {
    for (int during = 0; during <= 1; during++) {
      Pluck a, b;
      pluck(&a, shift(pairs[i][0], -25), 5);
      pluck(&b, shift(pairs[i][1], 25), 6);
      const bool octave = fabs(fabs(log2(pairs[i][1] / pairs[i][0])) - 1.0) < 0.01;
      a.decay_s = b.decay_s = octave || during ? 0.5 : 0.25;
      const Loop r = loop(&g_tunings[0], &a, pairs[i][0], true, &b, during);
      const char *what = during ? "second" : "first";
      for (int k = 0; k < r.hints; k++) {
        CHECK(r.hint[k] == (k <= during ? HINT_HIGHER : HINT_LOWER), "%.0f then %.0f Hz, %s buzz: hint %d is %d",
              pairs[i][0], pairs[i][1], what, k, r.hint[k]);
      }
      if (!during) continue;
      CHECK(r.hints > 2, "%.0f then %.0f Hz: %d hints", pairs[i][0], pairs[i][1], r.hints);
      CHECK(r.onsets == 2, "%.0f then %.0f Hz: %d plucks heard", pairs[i][0], pairs[i][1], r.onsets);
      CHECK(fabs(1200.0 * log2(r.last_hz / b.f0)) < 10.0, "%.0f then %.0f Hz: ends on %.1f Hz", pairs[i][0], pairs[i][1], r.last_hz);
    }
  }
}

// The hints must lead every string from one tuning to its place in another, though
// they only see the nearest string: from up to 25 cents off the old place, until
// "in tune" at the new one, never the other way and never silent. If this fails for
// a new tuning, the nearest string is not enough to tell which one is meant.
static void test_change_of_tuning(void) {
  int moves = 0, fewest = MAX_HINTS;
  for (int a = 0; a < g_num_tunings; a++) {
    for (int b = 0; b < g_num_tunings; b++) {
      const Tuning *t = &g_tunings[b];
      for (int s = 0; s < t->num_strings; s++) {
        const int from = 100 * (g_tunings[a].midi[s] - t->midi[s]);
        if (from == 0) continue;
        moves++;
        const double target = tuning_midi_to_hz(t->midi[s], TUNING_DEFAULT_A4_HZ);
        const int sign = from < 0 ? -1 : 1;
        HintState h;
        hint_init(&h);
        for (int off = sign * from + 25; off >= 0; off--) {
          float cents;
          const int near = tuning_nearest_string(t, (float)shift(target, sign * off), TUNING_DEFAULT_A4_HZ, &cents);
          CHECK(near == s, "%s to %s, string %d, %d cents to go: taken for %d", g_tunings[a].name, t->name, s, off, near);
          hint_forget(&h);
          const Hint k = hint_next(&h, t, near, cents);
          sit_out(&h);
          if (off == HINT_IN_TUNE_CENTS || off == HINT_FAR_CENTS) continue;  // either will do on the edge
          CHECK(k == expected(sign * off), "%s to %s, string %d, %d cents to go: hint %d",
                g_tunings[a].name, t->name, s, off, k);
        }
        // The whole loop on a pluck at the old place, where the first hints are needed.
        for (int off = -25; off <= 25; off += 25) {
          Pluck p;
          pluck(&p, shift(target, from + off), (uint32_t)(100 * a + 10 * b + s + 1));
          const Loop r = loop(t, &p, p.f0, true, NULL, 0);
          int wrong = 0;
          for (int k = 0; k < r.hints; k++) wrong += r.hint[k] != expected(from + off);
          CHECK(wrong == 0 && r.hints >= 2, "%s to %s, string %d %+d c: %d of %d hints wrong",
                g_tunings[a].name, t->name, s, off, wrong, r.hints);
          if (r.hints < fewest) fewest = r.hints;
        }
      }
    }
  }
  CHECK(moves > 0, "no strings to move");
  if (g_verbose) printf("  changes of tuning: %d strings to move, at least %d hints in 3 s\n", moves, fewest);
}

// Beyond the usual limit, only the strings that another tuning moves get a hint, and
// only on that side. A new tuning in the table widens the limits: before changing the
// numbers here, check which far-off strings would then be taken for their neighbours.
static void test_limits(void) {
  static const int flat[3][5] = { { 80, 230, 80, 80, 80 }, { 80, 230, 80, 130, 80 }, { 80, 80, 80, 130, 80 } };
  static const int sharp[3][5] = { { 80, 80, 80, 130, 80 }, { 80, 80, 80, 80, 80 }, { 80, 230, 80, 80, 80 } };
  for (int i = 0; i < 3; i++) {
    const Tuning *t = &g_tunings[i];
    for (int s = 0; s < 5; s++) {
      CHECK(hint_limit(t, s, false) == flat[i][s] && hint_limit(t, s, true) == sharp[i][s],
            "%s, string %d: -%d to +%d", t->name, s, hint_limit(t, s, false), hint_limit(t, s, true));
      HintState h;
      hint_init(&h);
      CHECK(hint_next(&h, t, s, (float)-flat[i][s] - 1) == HINT_NONE, "%s, string %d too flat", t->name, s);
      CHECK(hint_next(&h, t, s, (float)sharp[i][s] + 1) == HINT_NONE, "%s, string %d too sharp", t->name, s);
    }
  }
}

void test_hint(void) {
  test_rules();
  test_missed_pulse();
  test_timing();
  test_limits();
  for (int i = 0; i < g_num_tunings; i++) test_plucks_with_buzzes(&g_tunings[i]);
  test_unprotected();
  test_change_of_tuning();
  test_pluck_during_buzz();
}
