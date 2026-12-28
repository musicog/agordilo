#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "pitch.h"
#include "synth.h"
#include "tuning.h"

#define SECONDS 1.2
#define N_SAMPLES ((size_t)(SECONDS * SYNTH_RATE))

extern int g_verbose;

typedef struct {
  int valid;              // valid readings anywhere
  int window_hops;        // analyses inside the coverage window
  int window_valid;       // ... of which valid
  double worst_cents;     // largest |error| of a valid (smoothed) reading
  int octave_errors;      // valid readings more than 600 cents out
  int onsets;
  double first_valid_s;   // after the pluck
} Run;

static double cents_err(double hz, double ref) { return 1200.0 * log2(hz / ref); }

// Feeds sig in chunks, as the watch would, and scores every result against
// true_hz. Coverage counts analyses between pluck_s + from_s and pluck_s + to_s.
static Run run(const int16_t *sig, size_t n, size_t chunk, double true_hz,
               double pluck_s, double from_s, double to_s) {
  PitchConfig cfg;
  pitch_default_config(&cfg);
  PitchDetector *d = malloc(sizeof(*d));
  pitch_init(d, &cfg);
  Run r;
  memset(&r, 0, sizeof(r));
  r.first_valid_s = -1.0;
  for (size_t i = 0; i < n; i += chunk) {
    const size_t len = i + chunk <= n ? chunk : n - i;
    PitchResult res;
    if (pitch_process(d, sig + i, len, &res) == 0) continue;
    const double t = (double)(i + len) / SYNTH_RATE - pluck_s;
    if (res.onset) r.onsets++;
    const bool in_window = t >= from_s && t <= to_s;
    r.window_hops += in_window;
    if (!res.valid || t <= 0.0) continue;  // score only readings of audio after the pluck
    r.valid++;
    r.window_valid += in_window;
    if (r.first_valid_s < 0) r.first_valid_s = t;
    if (true_hz > 0) {
      const double e = fabs(cents_err(res.hz, true_hz));
      if (e > r.worst_cents) r.worst_cents = e;
      if (e > 600.0) r.octave_errors++;
    }
  }
  free(d);
  return r;
}

static double coverage(const Run *r) {
  return r->window_hops ? (double)r->window_valid / r->window_hops : 0.0;
}

static void test_decimator_response(void) {
  // Gain of the 16 -> 8 kHz decimator, read from the detector's buffer.
  const double freqs[] = { 200, 1000, 3000, 5500, 7000 };
  const double min_db[] = { -0.1, -0.1, -0.3, -200, -200 };
  const double max_db[] = { 0.1, 0.1, 0.1, -60, -60 };
  for (int f = 0; f < 5; f++) {
    int16_t sig[4800];
    for (int i = 0; i < 4800; i++) sig[i] = (int16_t)lrint(16000.0 * sin(2 * M_PI * freqs[f] * i / 16000.0));
    PitchConfig cfg;
    pitch_default_config(&cfg);
    PitchDetector d;
    pitch_init(&d, &cfg);
    pitch_process(&d, sig, 4800, NULL);
    double ms = 0.0;
    for (int i = 2 * PITCH_SPAN - 400; i < 2 * PITCH_SPAN; i++) ms += (double)d.f16[i] * d.f16[i];
    const double gain_db = 20.0 * log10(sqrt(ms / 400.0) * sqrt(2.0) / 16000.0 + 1e-12);
    CHECK(gain_db >= min_db[f] && gain_db <= max_db[f], "%.0f Hz gain %.2f dB", freqs[f], gain_db);
  }
}

static void test_sines(void) {
  // Pure sines across the range: sub-cent accuracy, steady readings.
  double worst = 0.0, worst_cov = 1.0;
  for (double hz = 81.0; hz <= 695.0; hz *= 1.0293) {  // half-semitone steps, inside the range
    int16_t *sig = calloc(N_SAMPLES, sizeof(int16_t));
    for (size_t i = (size_t)(0.1 * SYNTH_RATE); i < N_SAMPLES; i++) {
      sig[i] = (int16_t)lrint(8000.0 * sin(2 * M_PI * hz * i / SYNTH_RATE));
    }
    Run r = run(sig, N_SAMPLES, 320, hz, 0.1, 0.15, 1.0);
    worst = fmax(worst, r.worst_cents);
    worst_cov = fmin(worst_cov, coverage(&r));
    CHECK(r.worst_cents < 1.0, "sine %.1f Hz: %.2f cents", hz, r.worst_cents);
    CHECK(coverage(&r) > 0.95, "sine %.1f Hz: coverage %.2f", hz, coverage(&r));
    free(sig);
  }
  if (g_verbose) printf("  sines 81-695 Hz: worst %.2f cents, min coverage %.2f\n", worst, worst_cov);
}

// Every distinct string pitch in the built-in tunings, detuned, with two
// spectra and three noise levels.
static void test_banjo_grid(void) {
  int notes[16], num_notes = 0;
  for (int t = 0; t < g_num_tunings; t++) {
    for (int s = 0; s < g_tunings[t].num_strings; s++) {
      const int m = g_tunings[t].midi[s];
      bool seen = false;
      for (int i = 0; i < num_notes; i++) seen = seen || notes[i] == m;
      if (!seen) notes[num_notes++] = m;
    }
  }
  const double detunes[] = { -50, -20, -5, 0, 5, 20, 50 };
  const double snrs[] = { 0, 20, 10 };            // 0 = no noise
  // At 10 dB the noise-floor gate (min_snr, 12 dB) keeps the detector mostly
  // silent by design: no coverage is required there, only that what it does
  // say is right.
  const double tolerance[] = { 2.0, 4.0, 5.0 };   // cents
  const double min_cov[] = { 0.9, 0.85, 0.0 };
  for (int prof = 0; prof < 2; prof++) {
    for (int ni = 0; ni < 3; ni++) {
      double worst = 0.0, worst_cov = 1.0, worst_first = 0.0;
      int octave = 0;
      for (int k = 0; k < num_notes; k++) {
        for (int di = 0; di < 7; di++) {
          const double hz = 440.0 * pow(2.0, (notes[k] - 69 + detunes[di] / 100.0) / 12.0);
          Pluck p;
          synth_default(&p, hz);
          if (prof == 1) synth_weak_fundamental(&p);
          p.snr_db = snrs[ni];
          p.seed = (uint32_t)(1000 * k + 10 * di + ni + 1);
          int16_t *sig = calloc(N_SAMPLES, sizeof(int16_t));
          synth_pluck_add(&p, sig, N_SAMPLES);
          Run r = run(sig, N_SAMPLES, 320, hz, p.start_s, 0.1, 0.6);
          free(sig);
          worst = fmax(worst, r.worst_cents);
          worst_cov = fmin(worst_cov, coverage(&r));
          worst_first = fmax(worst_first, r.first_valid_s);
          octave += r.octave_errors;
          CHECK(r.worst_cents < tolerance[ni], "%s midi %d %+g c snr %g: %.2f cents",
                prof ? "weak" : "bright", notes[k], detunes[di], snrs[ni], r.worst_cents);
          CHECK(coverage(&r) >= min_cov[ni], "%s midi %d %+g c snr %g: coverage %.2f",
                prof ? "weak" : "bright", notes[k], detunes[di], snrs[ni], coverage(&r));
          CHECK(r.onsets >= 1, "%s midi %d: no onset", prof ? "weak" : "bright", notes[k]);
        }
      }
      CHECK(octave == 0, "octave errors: %d", octave);
      if (g_verbose) {
        printf("  %-6s snr %-4s: worst %.2f cents, min coverage %.2f, first reading by %.0f ms, octave errors %d\n",
               prof ? "weak" : "bright", ni ? (ni == 1 ? "20" : "10") : "inf", worst, worst_cov,
               1000 * worst_first, octave);
      }
    }
  }
}

static void test_karplus(void) {
  // Physically plausible plucks with an exactly known pitch.
  double worst = 0.0;
  for (int delay = 23; delay <= 199; delay += 3) {  // 696 Hz down to 80 Hz
    const double hz = synth_karplus_hz(delay);
    int16_t *sig = calloc(N_SAMPLES, sizeof(int16_t));
    synth_karplus_add(delay, 8000.0, 0.1, (uint32_t)delay, sig, N_SAMPLES);
    // High Karplus-Strong plucks die away fast: cover only their first 300 ms.
    Run r = run(sig, N_SAMPLES, 320, hz, 0.1, 0.1, 0.3);
    free(sig);
    worst = fmax(worst, r.worst_cents);
    CHECK(r.worst_cents < 2.0, "karplus %.1f Hz: %.2f cents", hz, r.worst_cents);
    CHECK(coverage(&r) > 0.8, "karplus %.1f Hz: coverage %.2f", hz, coverage(&r));
  }
  if (g_verbose) printf("  karplus-strong 80-696 Hz: worst %.2f cents\n", worst);
}

static void test_rejects_silence_and_noise(void) {
  int16_t *sig = calloc(N_SAMPLES, sizeof(int16_t));
  Run r = run(sig, N_SAMPLES, 320, 0, 0, 0, SECONDS);
  CHECK(r.valid == 0 && r.onsets == 0, "silence: %d readings, %d onsets", r.valid, r.onsets);
  const double rms[] = { 30, 300, 3000 };
  for (int i = 0; i < 3; i++) {
    memset(sig, 0, N_SAMPLES * sizeof(int16_t));
    synth_noise_add(rms[i], 77u + (uint32_t)i, sig, N_SAMPLES);
    r = run(sig, N_SAMPLES, 320, 0, 0, 0, SECONDS);
    CHECK(r.valid == 0, "white noise rms %.0f: %d readings", rms[i], r.valid);
  }
  free(sig);
}

static void test_sympathetic(void) {
  // The plucked string must win over another string ringing 20 dB down.
  const int pairs[][2] = { { 50, 55 }, { 55, 50 }, { 59, 62 }, { 62, 67 }, { 67, 55 }, { 48, 60 } };
  for (int i = 0; i < 6; i++) {
    const double hz = 440.0 * pow(2.0, (pairs[i][0] - 69) / 12.0);
    const double other = 440.0 * pow(2.0, (pairs[i][1] - 69) / 12.0);
    int16_t *sig = calloc(N_SAMPLES, sizeof(int16_t));
    Pluck ring;
    synth_default(&ring, other);
    ring.start_s = 0.0;
    ring.decay_s = 5.0;
    ring.attack_s = 0.0;
    ring.peak = 800.0;
    synth_pluck_add(&ring, sig, N_SAMPLES);
    Pluck p;
    synth_default(&p, hz);
    p.start_s = 0.3;
    p.seed = 99u + (uint32_t)i;
    synth_pluck_add(&p, sig, N_SAMPLES);
    // Start 0.2 s before the pluck; readings before it (the quiet string,
    // legitimately) are not scored.
    Run r = run(sig + (size_t)(0.3 * SYNTH_RATE) - 3200, N_SAMPLES - (size_t)(0.3 * SYNTH_RATE) + 3200,
                320, hz, 0.2, 0.1, 0.6);
    free(sig);
    CHECK(r.worst_cents < 3.0, "midi %d over %d: %.2f cents", pairs[i][0], pairs[i][1], r.worst_cents);
    // Readings stop once the plucked string is within min_snr of the ringing one.
    CHECK(coverage(&r) > 0.8, "midi %d over %d: coverage %.2f", pairs[i][0], pairs[i][1], coverage(&r));
  }
}

static void test_repluck_and_level(void) {
  // Two plucks of the same string 0.6 s apart: two onsets.
  int16_t *sig = calloc(2 * N_SAMPLES, sizeof(int16_t));
  Pluck p;
  synth_default(&p, 146.83);
  synth_pluck_add(&p, sig, 2 * N_SAMPLES);
  p.start_s = 0.7;
  p.seed = 4242;
  synth_pluck_add(&p, sig, 2 * N_SAMPLES);
  Run r = run(sig, 2 * N_SAMPLES, 320, 146.83, 0.1, 0.1, 0.5);
  CHECK(r.onsets == 2, "re-pluck: %d onsets", r.onsets);
  CHECK(r.worst_cents < 2.0, "re-pluck: %.2f cents", r.worst_cents);

  // A quiet pluck (peak about -40 dBFS) is still read.
  memset(sig, 0, 2 * N_SAMPLES * sizeof(int16_t));
  synth_default(&p, 196.0);
  p.peak = 330.0;
  synth_pluck_add(&p, sig, N_SAMPLES);
  r = run(sig, N_SAMPLES, 320, 196.0, 0.1, 0.1, 0.5);
  CHECK(r.worst_cents < 2.0 && coverage(&r) > 0.8, "quiet pluck: %.2f cents, coverage %.2f",
        r.worst_cents, coverage(&r));
  free(sig);
}

static void test_chunking(void) {
  // Results don't depend on how the samples are chunked.
  int16_t *sig = calloc(N_SAMPLES, sizeof(int16_t));
  Pluck p;
  synth_default(&p, 261.63);
  synth_pluck_add(&p, sig, N_SAMPLES);
  PitchConfig cfg;
  pitch_default_config(&cfg);
  PitchDetector *a = malloc(sizeof(*a)), *b = malloc(sizeof(*b));
  pitch_init(a, &cfg);
  pitch_init(b, &cfg);
  int mismatches = 0;
  for (size_t i = 0; i + 320 <= N_SAMPLES; i += 320) {
    PitchResult ra, rb;
    memset(&rb, 0, sizeof(rb));
    pitch_process(a, sig + i, 320, &ra);
    for (size_t j = 0; j < 320; j += 64) pitch_process(b, sig + i + j, 64, &rb);
    if (ra.valid != rb.valid || ra.hz != rb.hz || ra.onset != rb.onset) mismatches++;
  }
  CHECK(mismatches == 0, "%d mismatched results between 320- and 64-sample chunks", mismatches);
  free(a);
  free(b);
  free(sig);
}

static void test_filter_saturates(void) {
  // The input that drives the filter hardest: full scale, with the signs of its
  // taps (zero taps get zero). Its output would reach 1.44 times full scale and
  // must clip there, not wrap round to the opposite sign.
  int8_t sign[HALFBAND_TAPS] = { 0 };
  const int mid = HALFBAND_TAPS / 2;
  sign[mid] = 1;
  for (int off = 1; off <= mid; off += 2) sign[mid - off] = sign[mid + off] = (off / 2) % 2 ? -1 : 1;
  for (int flip = 0; flip < 2; flip++) {
    int16_t sig[HALFBAND_TAPS];
    for (int i = 0; i < HALFBAND_TAPS; i++) {
      const int s = flip ? -sign[i] : sign[i];
      sig[i] = (int16_t)(s > 0 ? 32767 : (s < 0 ? -32768 : 0));
    }
    PitchConfig cfg;
    pitch_default_config(&cfg);
    PitchDetector d;
    pitch_init(&d, &cfg);
    pitch_process(&d, sig, HALFBAND_TAPS, NULL);
    const int y = d.f16[d.fill - 1];
    CHECK(y == (flip ? -32768 : 32767), "worst-case input gives %d", y);
  }
}

static void test_full_scale(void) {
  // Differences between samples at opposite extremes square to nearly 2^32, and
  // hundreds of those are summed: overflow shows only near full scale.
  double worst_sine = 0.0, worst_square = 0.0, worst_diff = 0.0;
  for (int square = 0; square < 2; square++) {
    for (double hz = 81.0; hz <= 695.0; hz *= 1.0293) {
      int16_t *sig = calloc(N_SAMPLES, sizeof(int16_t));
      // The square wave is a sine clipped 20 times over: a badly overloaded microphone.
      // Its edges fall on whole samples, which by itself costs about 2 cents near 650 Hz.
      const double amp = square ? 20 * 32767.0 : 32767.0;
      for (size_t i = (size_t)(0.1 * SYNTH_RATE); i < N_SAMPLES; i++) {
        const double v = amp * sin(2 * M_PI * hz * i / SYNTH_RATE);
        sig[i] = (int16_t)lrint(fmax(-32768.0, fmin(32767.0, v)));
      }
      Run r = run(sig, N_SAMPLES, 320, hz, 0.1, 0.15, 1.0);
      const char *name = square ? "square" : "sine";
      double *worst = square ? &worst_square : &worst_sine;
      *worst = fmax(*worst, r.worst_cents);
      CHECK(r.worst_cents < (square ? 3.0 : 1.0), "full-scale %s %.1f Hz: %.2f cents", name, hz,
            r.worst_cents);
      CHECK(coverage(&r) > 0.95, "full-scale %s %.1f Hz: coverage %.2f", name, hz, coverage(&r));

      // The coarse difference function against a double-precision reference.
      PitchConfig cfg;
      pitch_default_config(&cfg);
      PitchDetector d;
      PitchResult res;
      pitch_init(&d, &cfg);
      pitch_process(&d, sig + N_SAMPLES - 3200, 3200, &res);
      free(sig);
      const int16_t *x = d.f16 + 2 * PITCH_SPAN - 2 * (PITCH_WINDOW + d.tau_max + 2);
      for (int tau = 1; tau <= d.tau_max + 1; tau++) {
        double ref = 0.0;
        for (int j = 0; j < PITCH_WINDOW; j++) {
          const double e = (double)x[2 * j] - x[2 * (j + tau)];
          ref += e * e;
        }
        worst_diff = fmax(worst_diff, fabs(d.diff[tau] - ref) / fmax(ref, 1.0));
      }
      double sq = 0.0;
      for (int j = 1; j <= PITCH_HOP; j++) {
        const double v = d.f16[2 * PITCH_SPAN - 2 * j] / 32768.0;
        sq += v * v;
      }
      const double level = sqrt(sq / PITCH_HOP);
      CHECK(fabs(res.level - level) < 1e-5, "full-scale %s %.1f Hz: level %.5f, not %.5f", name, hz,
            res.level, level);
    }
  }
  CHECK(worst_diff < 1e-6, "difference function off by %.2g", worst_diff);
  if (g_verbose) {
    printf("  full scale 81-695 Hz: worst %.2f cents (sine), %.2f cents (clipped)\n", worst_sine,
           worst_square);
  }
}

static void test_inharmonicity(void) {
  // A stiff string's upper partials run sharp, so a period detector reads a
  // little sharp of the fundamental until they decay. Bound that bias for a
  // string far stiffer than a banjo's (B = 1e-4) on the 5th string.
  Pluck p;
  synth_default(&p, 392.0);
  p.inharm_b = 1e-4;
  int16_t *sig = calloc(N_SAMPLES, sizeof(int16_t));
  synth_pluck_add(&p, sig, N_SAMPLES);
  Run r = run(sig, N_SAMPLES, 320, 392.0, p.start_s, 0.1, 0.6);
  free(sig);
  CHECK(r.worst_cents < 5.0, "B=1e-4: %.2f cents", r.worst_cents);
  if (g_verbose) printf("  inharmonic g4 (B=1e-4): worst %.2f cents\n", r.worst_cents);
}

// Rumble from the room or the hand is below every string. A hop of 20 ms holds less than
// one swing of it, so its energy jumps from hop to hop: that is not a pluck. On the watch
// it was taken for up to 25 plucks a second once a string had faded.
static void test_rumble(void) {
  static const double hz[] = { 8.0, 13.0, 21.0, 34.0 };
  for (int k = 0; k < 4; k++) {
    for (int with = 0; with <= 1; with++) {
      const size_t n = 4 * SYNTH_RATE;
      int16_t *sig = calloc(n, sizeof(int16_t));
      if (with) {
        Pluck p;
        synth_default(&p, 146.83);
        p.peak = 2500;
        p.start_s = 0.5;
        synth_pluck_add(&p, sig, n);
      }
      for (size_t i = 0; i < n; i++) sig[i] = (int16_t)(sig[i] + lrint(100.0 * sin(2.0 * M_PI * hz[k] * (double)i / SYNTH_RATE)));
      PitchConfig cfg;
      pitch_default_config(&cfg);
      PitchDetector d;
      pitch_init(&d, &cfg);
      int plucks = 0;
      for (size_t i = 0; i + 320 <= n; i += 320) {
        PitchResult r;
        pitch_process(&d, sig + i, 320, &r);
        plucks += i >= SYNTH_RATE / 4 && r.onset;  // the start itself is a jump
      }
      CHECK(plucks >= with && plucks <= 2 * with, "%.0f Hz rumble%s: %d plucks", hz[k], with ? " and one pluck" : "", plucks);
      free(sig);
    }
  }
}

void test_pitch(void) {
  test_decimator_response();
  test_filter_saturates();
  test_sines();
  test_full_scale();
  test_banjo_grid();
  test_karplus();
  test_inharmonicity();
  test_rejects_silence_and_noise();
  test_sympathetic();
  test_repluck_and_level();
  test_chunking();
  test_rumble();
}
