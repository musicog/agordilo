#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "strum.h"
#include "synth.h"

#define N_SAMPLES (SYNTH_RATE * 8 / 5)  // 1.6 s
#define FRAME 320
#define STRUM_AT 0.4

extern int g_verbose;

// The app's tunings first, then others it may get.
static const Tuning k_many[] = {
  { "Open G",   "gDGBD", 5, { 67, 50, 55, 59, 62 } },
  { "Sawmill",  "gDGCD", 5, { 67, 50, 55, 60, 62 } },
  { "Double C", "gCGCD", 5, { 67, 48, 55, 60, 62 } },
  { "Open C",   "gCGCE", 5, { 67, 48, 55, 60, 64 } },
  { "Drop C",   "gCGBD", 5, { 67, 48, 55, 59, 62 } },
  { "Open D",   "fDFAD", 5, { 66, 50, 54, 57, 62 } },
};
#define NUM_MANY ((int)(sizeof(k_many) / sizeof(k_many[0])))

static StrumListener s_listener;
static int16_t s_buf[2 * N_SAMPLES];

typedef struct {
  double cents[TUNING_MAX_STRINGS];  // detuning of each string
  double level[TUNING_MAX_STRINGS];  // relative to the others; 0 leaves the string out
  double spread_s;                   // from one string to the next
  double snr_db;
  double a4_hz;
  uint32_t seed;
  int hollow;                        // this string lacks its fundamental, counted from 1; 0: none
} Strum;

static Strum even_strum(uint32_t seed) {
  Strum s = { { 0 }, { 1, 1, 1, 1, 1 }, 0.02, 30.0, 440.0, seed, 0 };
  return s;
}

// Mixes a strum from the 4th string to the 1st, then the 5th, into out.
static void add_strum(const Tuning *t, const Strum *s, double at, int16_t *out, size_t n) {
  for (int i = 0; i < t->num_strings; i++) {
    const int string = (i + 1) % t->num_strings;
    if (s->level[string] <= 0.0) continue;
    Pluck p;
    synth_default(&p, s->a4_hz * pow(2.0, (t->midi[string] - 69 + s->cents[string] / 100.0) / 12.0));
    p.peak = 3000.0 * s->level[string];
    if (string == s->hollow - 1) p.harm_amp[0] = 0.0;
    p.start_s = at + i * s->spread_s;
    p.seed = s->seed * 10 + (uint32_t)string + 1;
    synth_pluck_add(&p, out, n);
  }
  synth_noise_add(3000.0 * pow(10.0, -s->snr_db / 20.0), s->seed + 77, out, n);
}

typedef struct {
  int found, unsure, judged;  // how often
  double at;                  // s, when the last verdict came
  StrumResult last;
} Heard;

static Heard listen(const Tuning *tunings, int num, float a4_hz, const int16_t *x, size_t n, size_t chunk) {
  Heard h;
  memset(&h, 0, sizeof(h));
  h.last.best = -1;
  strum_init(&s_listener, tunings, num, a4_hz);
  for (size_t i = 0; i < n; i += chunk) {
    bool judged;
    StrumResult r;
    const StrumVerdict v = strum_process(&s_listener, x + i, n - i < chunk ? n - i : chunk, &r, &judged);
    h.judged += judged;
    if (v == STRUM_NOTHING) continue;
    h.last = r;
    h.at = (double)(i + chunk) / SYNTH_RATE;
    if (v == STRUM_FOUND) h.found++;
    else h.unsure++;
  }
  return h;
}

static Heard hear_strum(const Tuning *tunings, int num, int which, const Strum *s) {
  memset(s_buf, 0, sizeof(s_buf));
  add_strum(&tunings[which], s, STRUM_AT, s_buf, N_SAMPLES);
  return listen(tunings, num, (float)s->a4_hz, s_buf, N_SAMPLES, FRAME);
}

static void test_in_tune(void) {
  for (int i = 0; i < g_num_tunings; i++) {
    CHECK(memcmp(g_tunings[i].midi, k_many[i].midi, 5) == 0, "k_many starts with the app's tunings");
  }
  for (int num = g_num_tunings; num <= NUM_MANY; num += NUM_MANY - g_num_tunings) {
    for (int i = 0; i < num; i++) {
      for (uint32_t seed = 1; seed <= 5; seed++) {
        const Strum s = even_strum(seed);
        const Heard h = hear_strum(k_many, num, i, &s);
        // Among more tunings some come close to each other: "not sure" is allowed there.
        CHECK(h.found + h.unsure == 1 && h.last.best == i && (h.found || num > g_num_tunings),
              "%s of %d: found %d, unsure %d, best %d, explained %.2f, margin %.2f, weakest %.2f", k_many[i].name, num,
              h.found, h.unsure, h.last.best, h.last.explained, h.last.margin, h.last.weakest);
        CHECK(h.at > STRUM_AT + 0.55 && h.at < STRUM_AT + 0.75, "%s: heard at %.2f s", k_many[i].name, h.at);
      }
    }
  }
}

// The fundamental of the 3rd string often gets lost on the way to the watch. In open G it
// is the only partial that no other string has.
static void test_hollow_third(void) {
  for (int i = 0; i < g_num_tunings; i++) {
    for (uint32_t seed = 1; seed <= 10; seed++) {
      Strum s = even_strum(200 + seed);
      s.hollow = 3;
      const Heard h = hear_strum(g_tunings, g_num_tunings, i, &s);
      CHECK(h.found == 1 && h.last.best == i, "%s without G3's fundamental: found %d, best %d, weakest %.2f",
            g_tunings[i].name, h.found, h.last.best, h.last.weakest);
    }
  }
}

// The 4th string is often faint too. Open G still differs from the others in the 2nd.
// Sawmill and double C differ in the 4th alone: there "not sure" is right, the wrong one
// of the two is not.
static void test_faint_fourth(void) {
  int open_g = 0;
  for (int i = 0; i < g_num_tunings; i++) {
    for (uint32_t seed = 1; seed <= 10; seed++) {
      Strum s = even_strum(200 + seed);
      s.level[1] = 0.04;
      const Heard h = hear_strum(g_tunings, g_num_tunings, i, &s);
      CHECK(!h.found || h.last.best == i, "%s, faint 4th string: taken for %d", g_tunings[i].name, h.last.best);
      if (i == 0) open_g += h.found;
    }
  }
  CHECK(open_g >= 9, "open G, faint 4th string: only %d of 10 recognised", open_g);
}

// Out of tune, slow, or with one string weak: the right tuning or none.
static void test_never_wrong(void) {
  int right = 0, wrong = 0, total = 0;
  srand(1);
  for (int i = 0; i < g_num_tunings; i++) {
    for (uint32_t trial = 0; trial < 60; trial++) {
      Strum s = even_strum(100 + trial);
      for (int j = 0; j < 5; j++) s.cents[j] = -30.0 + 60.0 * rand() / RAND_MAX;
      s.spread_s = 0.005 + 0.045 * rand() / RAND_MAX;
      if (trial % 3 == 1) s.level[rand() % 5] = 0.3;
      if (trial % 3 == 2) s.snr_db = 15.0;
      const Heard h = hear_strum(g_tunings, g_num_tunings, i, &s);
      total++;
      if (h.found && h.last.best == i) right++;
      if (h.found && h.last.best != i) wrong++;
    }
  }
  if (g_verbose) printf("strum: up to 30 cents out, %d of %d recognised, %d wrong\n", right, total, wrong);
  CHECK(wrong == 0, "%d of %d wrong", wrong, total);
  CHECK(right * 10 >= total * 7, "only %d of %d recognised", right, total);
}

static void test_not_a_strum(void) {
  // One string alone fits every tuning that has it: never a tuning.
  for (int string = 0; string < 5; string++) {
    Strum s = even_strum(7);
    for (int j = 0; j < 5; j++) s.level[j] = j == string ? 2.0 : 0.0;
    const Heard h = hear_strum(g_tunings, g_num_tunings, 0, &s);
    CHECK(h.found == 0, "string %d alone taken for a tuning", string);
    CHECK(h.judged > 0, "string %d alone was not heard", string);
  }
  // Without the string that tells them apart, open G and sawmill are the same.
  Strum s = even_strum(8);
  s.level[3] = 0.0;
  const Heard same = hear_strum(g_tunings, 2, 0, &s);
  CHECK(same.found == 0 && same.unsure == 1, "2nd string missing: found %d, unsure %d", same.found, same.unsure);

  memset(s_buf, 0, sizeof(s_buf));
  Heard h = listen(g_tunings, g_num_tunings, 440.0f, s_buf, N_SAMPLES, FRAME);
  CHECK(h.judged == 0, "silence judged");
  synth_noise_add(300.0, 5, s_buf, N_SAMPLES);
  h = listen(g_tunings, g_num_tunings, 440.0f, s_buf, N_SAMPLES, FRAME);
  CHECK(h.judged == 0, "steady noise from the start judged");
  // Noise that sets in is judged, but is nothing.
  memset(s_buf, 0, sizeof(s_buf));
  synth_noise_add(1500.0, 6, s_buf + N_SAMPLES / 4, N_SAMPLES * 3 / 4);
  h = listen(g_tunings, g_num_tunings, 440.0f, s_buf, N_SAMPLES, FRAME);
  CHECK(h.judged == 1 && h.found + h.unsure == 0, "noise: judged %d, found %d, unsure %d", h.judged, h.found, h.unsure);
}

// A button makes a click. It says nothing by itself and does not spoil the strum after it.
static void test_click(void) {
  for (int ms = 60; ms <= 400; ms += 20) {
    memset(s_buf, 0, sizeof(s_buf));
    if (ms > 60) {
      const Strum s = even_strum(3);
      add_strum(&g_tunings[1], &s, STRUM_AT, s_buf, N_SAMPLES);
    } else {
      synth_noise_add(5.0, 3, s_buf, N_SAMPLES);
    }
    synth_noise_add(8000.0, 4, s_buf + (int)((STRUM_AT - ms / 1000.0) * SYNTH_RATE), 200);
    const Heard h = listen(g_tunings, g_num_tunings, 440.0f, s_buf, N_SAMPLES, FRAME);
    if (ms > 60) CHECK(h.found == 1 && h.last.best == 1, "click %d ms before: found %d, best %d", ms, h.found, h.last.best);
    else CHECK(h.judged == 0, "a click alone judged");
  }
}

// A second strum over the first one, still ringing, in another tuning after retuning.
static void test_again(void) {
  memset(s_buf, 0, sizeof(s_buf));
  Strum s = even_strum(11);
  for (int j = 0; j < 5; j++) s.level[j] = 0.4;
  add_strum(&g_tunings[2], &s, STRUM_AT, s_buf, N_SAMPLES);
  const Strum louder = even_strum(12);
  add_strum(&g_tunings[2], &louder, 0.0, s_buf + N_SAMPLES, N_SAMPLES);
  const Heard h = listen(g_tunings, g_num_tunings, 440.0f, s_buf, 2 * N_SAMPLES, FRAME);
  CHECK(h.found == 2 && h.last.best == 2, "two strums: found %d, best %d", h.found, h.last.best);
}

static void test_chunks_and_reference(void) {
  Strum s = even_strum(21);
  const Heard whole = hear_strum(g_tunings, g_num_tunings, 1, &s);
  static const size_t chunks[] = { 1, 160, 333, 1000 };
  for (int i = 0; i < 4; i++) {
    const Heard h = listen(g_tunings, g_num_tunings, 440.0f, s_buf, N_SAMPLES, chunks[i]);
    CHECK(h.found == whole.found && memcmp(&h.last, &whole.last, sizeof(h.last)) == 0, "chunks of %d", (int)chunks[i]);
  }
  // The whole banjo 80 cents flat: only a reference that is as flat makes sense of it.
  s.a4_hz = 440.0 * pow(2.0, -80.0 / 1200.0);
  const Heard flat = hear_strum(g_tunings, g_num_tunings, 1, &s);
  CHECK(flat.found == 1 && flat.last.best == 1, "reference %.1f Hz: found %d", s.a4_hz, flat.found);
  const Heard at440 = listen(g_tunings, g_num_tunings, 440.0f, s_buf, N_SAMPLES, FRAME);
  CHECK(at440.found == 0, "80 cents flat taken for %d", at440.last.best);
}

// Full scale must not overflow the integer transform.
static void test_loud(void) {
  memset(s_buf, 0, sizeof(s_buf));
  const Strum s = even_strum(31);
  add_strum(&g_tunings[0], &s, STRUM_AT, s_buf, N_SAMPLES);
  int peak = 1;
  for (int i = 0; i < N_SAMPLES; i++) peak = abs(s_buf[i]) > peak ? abs(s_buf[i]) : peak;
  for (int i = 0; i < N_SAMPLES; i++) s_buf[i] = (int16_t)(s_buf[i] * 32767.0 / peak);
  const Heard h = listen(g_tunings, g_num_tunings, 440.0f, s_buf, N_SAMPLES, FRAME);
  CHECK(h.found == 1 && h.last.best == 0, "full scale: found %d, best %d", h.found, h.last.best);
  // The worst case: a constant full-scale square wave in the middle of the range.
  for (int i = 0; i < N_SAMPLES; i++) s_buf[i] = i < N_SAMPLES / 4 ? 0 : (i / 40) % 2 ? 32767 : -32768;
  const Heard square = listen(g_tunings, g_num_tunings, 440.0f, s_buf, N_SAMPLES, FRAME);
  CHECK(square.found == 0, "a 200 Hz square wave taken for a tuning");
}

void test_strum(void) {
  test_in_tune();
  test_hollow_third();
  test_faint_fourth();
  test_never_wrong();
  test_not_a_strum();
  test_click();
  test_again();
  test_chunks_and_reference();
  test_loud();
}
