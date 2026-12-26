#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "pitch.h"
#include "steady.h"
#include "synth.h"

#define N_SAMPLES ((size_t)(1.2 * SYNTH_RATE))

extern int g_verbose;

static double shift(double hz, double cents) { return hz * pow(2.0, cents / 1200.0); }

// Feeds one made-up estimate; returns the reading, or 0 if there is none.
static float feed(SteadyPitch *s, double raw_hz, bool onset) {
  PitchResult r;
  memset(&r, 0, sizeof(r));
  r.valid = raw_hz > 0.0;
  r.onset = onset;
  r.raw_hz = r.hz = (float)raw_hz;
  float hz = 0.0f;
  return steady_add(s, &r, &hz) ? hz : 0.0f;
}

// Feeds n equal estimates; returns how many gave a reading.
static int feed_n(SteadyPitch *s, double raw_hz, int n) {
  int shown = 0;
  for (int i = 0; i < n; i++) shown += feed(s, raw_hz, false) > 0.0f;
  return shown;
}

static void test_run_length_and_spread(void) {
  SteadyPitch s;
  steady_init(&s);
  CHECK(feed_n(&s, 196.0, STEADY_RUN - 1) == 0, "too short a run");
  CHECK(feed(&s, 196.0, false) == 196.0f, "full run");
  CHECK(feed(&s, 0.0, false) == 0.0f, "no estimate, no reading");
  CHECK(feed_n(&s, 196.0, STEADY_RUN - 1) == 0, "a gap starts the run again");
  CHECK(feed_n(&s, 196.0, 1) == 1, "full run after a gap");
  // The limits, from both sides and in both directions.
  for (int sign = -1; sign <= 1; sign += 2) {
    steady_init(&s);
    feed_n(&s, 196.0, STEADY_RUN - 1);
    CHECK(feed(&s, shift(196.0, sign * (STEADY_CENTS - 0.2)), false) > 0.0f, "just inside the spread");
    steady_init(&s);
    feed_n(&s, 196.0, STEADY_RUN - 1);
    CHECK(feed(&s, shift(196.0, sign * (STEADY_CENTS + 0.2)), false) == 0.0f, "just outside the spread");
  }
}

static void test_octave_hold(void) {
  SteadyPitch s;
  for (int up = 0; up <= 1; up++) {
    const double held = up ? 146.8 : 392.0, other = up ? 293.6 : 196.0;
    steady_init(&s);
    feed(&s, held, true);
    feed_n(&s, held, STEADY_RUN);
    bool ok = true;
    for (int i = 0; i < 60; i++) ok = ok && fabs(feed(&s, i % 7 < 4 ? other : held, false) - held) < 0.01;
    CHECK(ok, "flicker an octave %s stays on %.1f Hz", up ? "up" : "down", held);
    CHECK(feed(&s, 0.0, false) == 0.0f && feed_n(&s, other, STEADY_RUN) == 1 && fabs(s.held_hz - held) < 0.01,
          "the octave outlasts a gap");
    // A new pluck is free to be the other string.
    feed(&s, other, true);
    CHECK(feed_n(&s, other, STEADY_RUN - 1) == 1 && fabs(s.held_hz - other) < 0.01, "new pluck, got %.1f", s.held_hz);
  }
  // Folding reaches STEADY_FOLD_CENTS from the octave and no further.
  for (int sign = -1; sign <= 1; sign += 2) {
    steady_init(&s);
    feed_n(&s, 196.0, STEADY_RUN);
    feed_n(&s, shift(392.0, sign * (STEADY_FOLD_CENTS - 0.2)), STEADY_RUN);
    CHECK(s.held_hz < 220.0f, "just inside the fold, got %.1f", s.held_hz);
    steady_init(&s);
    feed_n(&s, 196.0, STEADY_RUN);
    feed_n(&s, shift(392.0, sign * (STEADY_FOLD_CENTS + 0.2)), STEADY_RUN);
    CHECK(s.held_hz > 220.0f, "just outside the fold, got %.1f", s.held_hz);
  }
  // Another string that isn't an octave away is followed without an onset.
  steady_init(&s);
  feed_n(&s, 293.7, STEADY_RUN);
  feed_n(&s, 246.9, STEADY_RUN);
  CHECK(fabs(s.held_hz - 246.9) < 0.01, "D4 to B3, got %.1f", s.held_hz);
}

// After a gap: a shorter run near the held reading, the full run elsewhere or later.
static void test_resume(void) {
  SteadyPitch s;
  steady_init(&s);
  steady_resume(&s);
  CHECK(feed_n(&s, 196.0, STEADY_RUN - 1) == 0, "nothing held: full run");
  for (int sign = -1; sign <= 1; sign += 2) {
    for (int far = 0; far <= 1; far++) {
      steady_init(&s);
      feed_n(&s, 196.0, STEADY_RUN);
      steady_resume(&s);
      const double hz = shift(196.0, sign * (STEADY_NEAR_CENTS + (far ? 1.0 : -1.0)));
      const int need = far ? STEADY_RUN : STEADY_SHORT_RUN;
      CHECK(feed_n(&s, hz, need - 1) == 0, "%s, %+d: too short a run", far ? "far" : "near", sign);
      CHECK(feed_n(&s, hz, 1) == 1 && fabs(s.held_hz - hz) < 0.01, "%s, %+d: full run", far ? "far" : "near", sign);
    }
  }
  // The octave is still held: the open string that rings along is folded back.
  steady_init(&s);
  feed_n(&s, 392.0, STEADY_RUN);
  steady_resume(&s);
  CHECK(feed_n(&s, 196.0, STEADY_SHORT_RUN) == 1 && fabs(s.held_hz - 392.0) < 0.01, "octave held, got %.1f", s.held_hz);
  // Without a gap, or long after it, the short run does not count.
  feed_n(&s, 392.0, STEADY_SHORT_FOR);
  feed(&s, 0.0, false);
  CHECK(feed_n(&s, 392.0, STEADY_RUN - 1) == 0, "long after the gap");
  // Nor does it after a new pluck.
  steady_resume(&s);
  feed(&s, 392.0, true);
  CHECK(feed_n(&s, 392.0, STEADY_RUN - 2) == 0, "new pluck");
}

typedef struct {
  int valid, shown;      // detector readings, and those the steady check lets through
  double worst_cents;    // largest error of a shown reading
  double first_valid_s, first_shown_s;
} Run;

// Runs a signal through the detector and the steady check. true_hz may be 0.
static Run run(const int16_t *sig, size_t n, double true_hz) {
  PitchConfig cfg;
  pitch_default_config(&cfg);
  PitchDetector *d = malloc(sizeof(*d));
  pitch_init(d, &cfg);
  SteadyPitch s;
  steady_init(&s);
  Run r = { 0, 0, 0.0, -1.0, -1.0 };
  for (size_t i = 0; i + 320 <= n; i += 320) {
    PitchResult res;
    float hz;
    if (pitch_process(d, sig + i, 320, &res) == 0) continue;
    const double t = (double)(i + 320) / SYNTH_RATE;
    if (res.valid && r.valid++ == 0) r.first_valid_s = t;
    if (!steady_add(&s, &res, &hz)) continue;
    if (r.shown++ == 0) r.first_shown_s = t;
    if (true_hz > 0.0) r.worst_cents = fmax(r.worst_cents, fabs(1200.0 * log2(hz / true_hz)));
  }
  free(d);
  return r;
}

// A voice-like tone (12 partials, amplitude 1/k) whose pitch moves from hz by
// rate cents per second, or swings by +-depth cents, rate times a second. Starts
// after 0.1 s of silence: the detector reads only what rises above the background.
static void voice(int16_t *out, size_t n, double hz, double rate, double depth) {
  const size_t start = SYNTH_RATE / 10;
  memset(out, 0, start * sizeof(int16_t));
  double phase = 0.0;
  for (size_t i = start; i < n; i++) {
    const double t = (double)(i - start) / SYNTH_RATE;
    const double cents = depth > 0.0 ? depth * sin(2 * M_PI * rate * t) : rate * t;
    phase += 2 * M_PI * shift(hz, cents) / SYNTH_RATE;
    double v = 0.0;
    for (int k = 1; k <= 12; k++) v += sin(k * phase) / k;
    out[i] = (int16_t)lrint(3000.0 * v);
  }
}

static void test_glides(void) {
  int16_t *sig = calloc(N_SAMPLES, sizeof(int16_t));
  const double starts[] = { 100, 130, 180, 240 };
  // Speech moves by hundreds of cents a second: nothing may get through. 20 cents
  // over a run of 8 estimates (140 ms from first to last) is 143 cents a second.
  const double fast[] = { -800, -400, -250, 250, 400, 800 };
  int detector = 0;
  for (int i = 0; i < 4; i++) {
    for (int j = 0; j < 6; j++) {
      voice(sig, N_SAMPLES, starts[i], fast[j], 0.0);
      const Run r = run(sig, N_SAMPLES, 0.0);
      detector += r.valid;
      CHECK(r.valid > 10, "%.0f Hz %+.0f c/s: the detector alone should follow it, got %d", starts[i], fast[j], r.valid);
      CHECK(r.shown == 0, "%.0f Hz %+.0f c/s: %d readings", starts[i], fast[j], r.shown);
    }
    // Turning a peg slowly must stay visible.
    for (int sign = -1; sign <= 1; sign += 2) {
      voice(sig, N_SAMPLES, starts[i], sign * 60.0, 0.0);
      const Run r = run(sig, N_SAMPLES, 0.0);
      CHECK(r.shown > 0.8 * (r.valid - STEADY_RUN), "%.0f Hz %+d c/s: %d of %d", starts[i], 60 * sign, r.shown, r.valid);
    }
  }
  if (g_verbose) printf("  glides of 250-800 cents/s: detector alone %d readings, steady 0\n", detector);
  // Intonation that swings +-100 cents three times a second lingers only at the turns.
  voice(sig, N_SAMPLES, 120.0, 3.0, 100.0);
  const Run r = run(sig, N_SAMPLES, 0.0);
  CHECK(r.valid > 10 && r.shown == 0, "swinging voice: %d of %d", r.shown, r.valid);
  free(sig);
}

static void test_plucks_get_through(void) {
  const double strings[] = { 146.83, 196.00, 246.94, 293.66, 392.00 };
  double worst = 0.0, worst_delay = 0.0;
  int16_t *sig = calloc(N_SAMPLES, sizeof(int16_t));
  for (int i = 0; i < 5; i++) {
    for (int noisy = 0; noisy <= 1; noisy++) {
      Pluck p;
      synth_default(&p, strings[i]);
      p.snr_db = noisy ? 20 : 0;
      p.seed = (uint32_t)(i + 1);
      memset(sig, 0, N_SAMPLES * sizeof(int16_t));
      synth_pluck_add(&p, sig, N_SAMPLES);
      const Run r = run(sig, N_SAMPLES, strings[i]);
      const double delay = r.first_shown_s - r.first_valid_s;
      worst = fmax(worst, r.worst_cents);
      worst_delay = fmax(worst_delay, delay);
      CHECK(r.shown >= 0.8 * (r.valid - STEADY_RUN) && r.shown > 0, "%.1f Hz: %d of %d", strings[i], r.shown, r.valid);
      CHECK(r.worst_cents < 4.0, "%.1f Hz: %.2f cents", strings[i], r.worst_cents);
      CHECK(delay < 0.25, "%.1f Hz: %.0f ms after the detector", strings[i], 1000 * delay);
    }
  }
  free(sig);
  if (g_verbose) printf("  steady plucks: worst %.2f cents, at most %.0f ms after the detector\n", worst, 1000 * worst_delay);
}

void test_steady(void) {
  test_run_length_and_spread();
  test_octave_hold();
  test_resume();
  test_glides();
  test_plucks_get_through();
}
