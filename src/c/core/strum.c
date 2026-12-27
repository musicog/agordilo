#include "strum.h"

#include <string.h>

#define FULL_SCALE_SQ 1073741824.0f  // 32768^2
#define GATE 1e-5f          // -50 dB of full scale (mean square): quieter sounds are not judged
#define SUDDEN 4.0f         // a strum starts at least 6 dB over the hops before it
#define FIRST_SOUND 1.0f    // stands for "before" at the start, so that nothing is sudden yet

#define DB 64               // units of the spectrum's levels
#define LOW_HZ 115          // where peaks are looked for: C3 is 131 Hz
#define HIGH_HZ 1400
#define NEAR_HZ 60          // a peak is compared with the bins this near ...
#define ABOVE_FLOOR (12 * DB)  // ... and must be this far above the 30th percentile of them
#define DYNAMIC (45 * DB)   // peaks further below the strongest are left out
#define WEIGHT_DB 35        // a peak's weight falls to 0 this far below the strongest

#define PARTIALS 6          // of each string, for explaining peaks
#define OWN_PARTIALS 5      // where a string can show that it is there ...
#define ANY_PARTIALS 3      // ... and for one with too few of its own
#define HIDING_PARTIALS 9   // of the others, which can pass for it: D3's 9th is near C4's 5th
#define FULL_CENTS 30.0f    // a partial explains a peak this near fully ...
#define ZERO_CENTS 50.0f    // ... and from here on not at all

#define MIN_EXPLAINED 0.65f
#define SHOWS 0.5f          // weight of the strings that differ against the explained share
#define MIN_MARGIN 0.2f
#define MIN_WEAKEST 0.05f   // which string is faint at the wrist changes from strum to strum
#define STRUM_LIKE 0.5f     // explained less than this, it was probably no strum at all

// --- spectrum -----------------------------------------------------------------

// sin(2 pi i / STRUM_FFT) for i up to a quarter of the circle, Q15.
static void make_sine(int16_t *t) {
  for (int i = 0; i <= STRUM_FFT / 4; i++) {
    const float x = 6.2831853f * (float)i / STRUM_FFT, x2 = x * x;
    const float y = x * (1.0f - x2 / 6 * (1.0f - x2 / 20 * (1.0f - x2 / 42 * (1.0f - x2 / 72))));
    const int32_t q = (int32_t)(y * 32768.0f + 0.5f);
    t[i] = (int16_t)(q > INT16_MAX ? INT16_MAX : q);
  }
}

// Sine and cosine for the first half of the circle, 0 <= i <= STRUM_FFT / 2.
static int32_t sine(const StrumListener *s, int i) {
  return i <= STRUM_FFT / 4 ? s->sine[i] : s->sine[STRUM_FFT / 2 - i];
}

static int32_t cosine(const StrumListener *s, int i) {
  return i <= STRUM_FFT / 4 ? s->sine[STRUM_FFT / 4 - i] : -s->sine[i - STRUM_FFT / 4];
}

static int32_t mul15(int32_t a, int32_t b) { return (int32_t)(((int64_t)a * b) >> 15); }

// Hann window over n samples, Q15, interpolated between the entries of the table.
static int32_t hann(const StrumListener *s, int i, int n) {
  if (2 * i > n - 1) i = n - 1 - i;
  const int pos = (i * STRUM_FFT * 16) / (n - 1), k = pos / 16;
  const int32_t c = cosine(s, k);
  const int32_t d = k < STRUM_FFT / 2 ? cosine(s, k + 1) - c : 0;
  return (32768 - c - d * (pos % 16) / 16) / 2;
}

// The window's samples as a transform of half the length: even samples are the real
// parts, odd ones the imaginary parts. No scaling between the stages: the sum of
// all windowed samples, times 8 for precision, stays below 2^29.
static void transform(StrumListener *s) {
  int32_t *z = s->fft;
  int32_t mean = 0;
  for (int i = 0; i < STRUM_WINDOW; i++) mean += s->buf.samples[i];
  mean /= STRUM_WINDOW;
  memset(z, 0, sizeof(s->fft));
  for (int i = 0; i < STRUM_WINDOW; i++) {
    z[i] = mul15(8 * (s->buf.samples[i] - mean), hann(s, i, STRUM_WINDOW));
  }
  const int n = STRUM_FFT / 2;
  for (int i = 1, j = 0; i < n; i++) {  // bit-reversed order
    int bit = n / 2;
    for (; j & bit; bit /= 2) j -= bit;
    j += bit;
    if (i >= j) continue;
    const int32_t re = z[2 * i], im = z[2 * i + 1];
    z[2 * i] = z[2 * j];
    z[2 * i + 1] = z[2 * j + 1];
    z[2 * j] = re;
    z[2 * j + 1] = im;
  }
  for (int half = 1; half < n; half *= 2) {
    for (int k = 0; k < half; k++) {
      const int32_t c = cosine(s, k * (n / half)), d = sine(s, k * (n / half));
      for (int i = k; i < n; i += 2 * half) {
        int32_t *a = z + 2 * i, *b = z + 2 * (i + half);
        const int32_t re = mul15(b[0], c) + mul15(b[1], d);
        const int32_t im = mul15(b[1], c) - mul15(b[0], d);
        b[0] = a[0] - re;
        b[1] = a[1] - im;
        a[0] += re;
        a[1] += im;
      }
    }
  }
}

static float log2_of(uint64_t v) {
  int e = 0;
  for (int step = 32; step > 0; step /= 2) {
    if (v >> (e + step)) e += step;
  }
  const uint32_t top = (uint32_t)(e > 23 ? v >> (e - 23) : v << (23 - e));
  return (float)e + tuning_log2((float)top * (1.0f / 8388608));
}

// Level of bin k of the full transform, 0 < k < STRUM_FFT / 2, in 1/64 dB.
static int16_t bin_level(const StrumListener *s, int k) {
  const int32_t *a = s->fft + 2 * k, *b = s->fft + 2 * (STRUM_FFT / 2 - k);
  const int32_t er = (a[0] + b[0]) / 2, ei = (a[1] - b[1]) / 2;  // from the even samples
  const int32_t or = (a[1] + b[1]) / 2, oi = (b[0] - a[0]) / 2;  // from the odd ones
  const int32_t c = cosine(s, k), d = sine(s, k);
  const int64_t re = er + mul15(or, c) + mul15(oi, d);
  const int64_t im = ei + mul15(oi, c) - mul15(or, d);
  const uint64_t power = (uint64_t)(re * re + im * im);
  return (int16_t)(power ? 3.0103f * DB * log2_of(power) : 0.0f);
}

static int hz_bin(int hz) { return hz * STRUM_FFT / STRUM_RATE; }

// Is it well above the background? True if more than 30% of the bins near it are
// below its level less ABOVE_FLOOR.
static bool stands_out(const int16_t *level, int k) {
  const int near = hz_bin(NEAR_HZ);
  int below = 0;
  for (int i = k - near; i < k + near; i++) below += level[i] < level[k] - ABOVE_FLOOR;
  return 10 * below > 3 * 2 * near;
}

// Fills s->peaks and returns their number.
static int find_peaks(StrumListener *s) {
  const int lo = hz_bin(LOW_HZ), hi = hz_bin(HIGH_HZ), near = hz_bin(NEAR_HZ);
  transform(s);
  int16_t *level = s->buf.level;
  for (int k = lo - near; k <= hi + near; k++) level[k] = bin_level(s, k);
  int max = level[lo];
  for (int k = lo; k < hi; k++) {
    if (level[k] > max) max = level[k];
  }
  StrumPeak *peaks = s->peaks;
  int n = 0, top = 0;
  for (int k = lo; k < hi; k++) {
    if (level[k] < level[k - 1] || level[k] <= level[k + 1] || level[k] <= max - DYNAMIC) continue;
    if (!stands_out(level, k)) continue;
    int at = n;
    if (n == STRUM_MAX_PEAKS) {  // no room: the weakest goes
      at = 0;
      for (int i = 1; i < n; i++) {
        if (level[peaks[i].bin] < level[peaks[at].bin]) at = i;
      }
      if (level[peaks[at].bin] >= level[k]) continue;
    } else {
      n++;
    }
    peaks[at].bin = k;
    if (level[k] > top) top = level[k];
  }
  for (int i = 0; i < n; i++) {
    const int k = peaks[i].bin;
    const float a = level[k - 1], b = level[k], c = level[k + 1];
    const float hz = ((float)k + 0.5f * (a - c) / (a - 2.0f * b + c)) * STRUM_RATE / STRUM_FFT;
    const float w = 1.0f - ((float)top - b) / (WEIGHT_DB * DB);
    peaks[i].cents = 1200.0f * tuning_log2(hz / s->a4_hz) + 6900.0f;
    peaks[i].weight = w > 0.0f ? w : 0.0f;
  }
  return n;
}

// --- comparing with the tunings --------------------------------------------------

// Partials 1 to 9, in cents above the fundamental.
static const float partial[HIDING_PARTIALS] = {
  0.0f, 1200.0f, 1901.955f, 2400.0f, 2786.314f, 3101.955f, 3368.826f, 3600.0f, 3803.910f
};

// How well one of the string's first n partials explains a peak, 0..1.
static float closeness(float peak_cents, int midi, int n) {
  float best = 0.0f;
  for (int k = 0; k < n; k++) {
    float off = peak_cents - 100.0f * (float)midi - partial[k];
    if (off < 0.0f) off = -off;
    const float c = off <= FULL_CENTS ? 1.0f : (ZERO_CENTS - off) / (ZERO_CENTS - FULL_CENTS);
    if (c > best) best = c;
  }
  return best;
}

static bool octave_above_another(const Tuning *t, int string) {
  for (int i = 0; i < t->num_strings; i++) {
    if (t->midi[string] == t->midi[i] + 12) return true;
  }
  return false;
}

// How well the other strings explain a peak: it is no evidence for this one then.
static float hidden(const Tuning *t, int string, float peak_cents) {
  float most = 0.0f;
  for (int i = 0; i < t->num_strings; i++) {
    const float c = i == string ? 0.0f : closeness(peak_cents, t->midi[i], HIDING_PARTIALS);
    if (c > most) most = c;
  }
  return most;
}

// How many partials the string has for itself, among those that can show it.
static int own_partials(const Tuning *t, int string, float a4_hz) {
  const float highest = 1200.0f * tuning_log2(HIGH_HZ / a4_hz) + 6900.0f;
  int n = 0;
  for (int k = 0; k < OWN_PARTIALS; k++) {
    const float cents = 100.0f * (float)t->midi[string] + partial[k];
    n += cents < highest && hidden(t, string, cents) <= 0.0f;
  }
  return n;
}

static void fit(const Tuning *t, const StrumPeak *peaks, int num_peaks, float a4_hz, StrumFit *f) {
  memset(f, 0, sizeof(*f));
  bool octave[TUNING_MAX_STRINGS], few[TUNING_MAX_STRINGS];
  for (int j = 0; j < t->num_strings; j++) {
    octave[j] = octave_above_another(t, j);
    few[j] = own_partials(t, j, a4_hz) < 2;
  }
  float all = 0.0f, explained = 0.0f;
  for (int i = 0; i < num_peaks; i++) {
    const StrumPeak *p = &peaks[i];
    if (p->weight <= 0.0f) continue;
    float most = 0.0f;
    for (int j = 0; j < t->num_strings; j++) {
      const float c = closeness(p->cents, t->midi[j], PARTIALS);
      if (c > most) most = c;
    }
    all += p->weight;
    explained += p->weight * most;
    if (most <= 0.0f) continue;
    for (int j = 0; j < t->num_strings; j++) {
      const float any = p->weight * closeness(p->cents, t->midi[j], ANY_PARTIALS);
      const float own = p->weight * closeness(p->cents, t->midi[j], OWN_PARTIALS) * (1.0f - hidden(t, j, p->cents));
      const float shows = octave[j] ? any : own, there = few[j] ? any : own;
      if (shows > f->shows[j]) f->shows[j] = shows;
      if (there > f->there[j]) f->there[j] = there;
    }
  }
  if (all > 0.0f) f->explained = explained / all;
}

// By how much tuning a fits better than b.
static float lead(const StrumListener *s, int a, int b) {
  const Tuning *t = &s->tunings[a], *u = &s->tunings[b];
  const StrumFit *f = &s->fits[a], *g = &s->fits[b];
  float shows = 0.0f;
  int differ = 0;
  for (int i = 0; i < t->num_strings && i < u->num_strings; i++) {
    if (t->midi[i] == u->midi[i]) continue;
    shows += f->shows[i] - g->shows[i];
    differ++;
  }
  return f->explained - g->explained + (differ ? SHOWS * shows / (float)differ : 0.0f);
}

static StrumVerdict judge(StrumListener *s, StrumResult *r) {
  s->num_peaks = find_peaks(s);
  for (int i = 0; i < s->num_tunings; i++) fit(&s->tunings[i], s->peaks, s->num_peaks, s->a4_hz, &s->fits[i]);
  // The best tuning is the one with the largest lead over its closest rival.
  r->best = r->second = -1;
  r->margin = 0.0f;
  for (int i = 0; i < s->num_tunings; i++) {
    float least = 1.0f;
    int rival = -1;
    for (int j = 0; j < s->num_tunings; j++) {
      if (j == i) continue;
      const float by = lead(s, i, j);
      if (rival < 0 || by < least) {
        least = by;
        rival = j;
      }
    }
    if (r->best >= 0 && least <= r->margin) continue;
    r->best = i;
    r->second = rival;
    r->margin = least;
  }
  r->explained = r->weakest = 0.0f;
  if (r->best < 0) return STRUM_NOTHING;
  const StrumFit *f = &s->fits[r->best];
  r->explained = f->explained;
  r->weakest = f->there[0];
  for (int i = 1; i < s->tunings[r->best].num_strings; i++) {
    if (f->there[i] < r->weakest) r->weakest = f->there[i];
  }
  if (r->explained < STRUM_LIKE) return STRUM_NOTHING;
  return r->explained >= MIN_EXPLAINED && r->margin >= MIN_MARGIN && r->weakest >= MIN_WEAKEST
             ? STRUM_FOUND : STRUM_UNSURE;
}

// --- listening ------------------------------------------------------------------

void strum_init(StrumListener *s, const Tuning *tunings, int num_tunings, float a4_hz) {
  memset(s, 0, sizeof(*s));
  s->tunings = tunings;
  s->num_tunings = num_tunings < STRUM_MAX_TUNINGS ? num_tunings : STRUM_MAX_TUNINGS;
  s->a4_hz = a4_hz;
  s->since = -1;
  for (int i = 0; i < STRUM_BEFORE; i++) s->before[i] = FIRST_SOUND;
  make_sine(s->sine);
}

static float mean_square(const int16_t *x, int n) {
  int64_t sum = 0;
  for (int i = 0; i < n; i++) sum += (int32_t)x[i] * x[i];
  return (float)sum / ((float)n * FULL_SCALE_SQ);
}

// A hop is complete. Returns true once the window after a sudden sound is full.
static bool add_hop(StrumListener *s) {
  const float now = mean_square(s->hop, STRUM_HOP);
  float quietest = s->before[0];
  for (int i = 1; i < STRUM_BEFORE; i++) {
    if (s->before[i] < quietest) quietest = s->before[i];
  }
  memmove(s->before, s->before + 1, sizeof(s->before) - sizeof(s->before[0]));
  s->before[STRUM_BEFORE - 1] = now;
  if (s->since >= 0) s->since++;
  // Within the first hops the same strum is still growing. Later, a new one starts over.
  if ((s->since < 0 || s->since >= STRUM_SKIP_HOPS) && now >= GATE && now > SUDDEN * quietest) s->since = 0;
  const int at = s->since - STRUM_SKIP_HOPS;
  if (s->since < 0 || at < 0) return false;
  memcpy(s->buf.samples + at * STRUM_HOP, s->hop, sizeof(s->hop));
  if (at < STRUM_WINDOW_HOPS - 1) return false;
  s->since = -1;
  return true;
}

StrumVerdict strum_process(StrumListener *s, const int16_t *samples, size_t n, StrumResult *out,
                           bool *judged) {
  StrumVerdict verdict = STRUM_NOTHING;
  if (judged) *judged = false;
  for (size_t i = 0; i < n; i++) {
    halfband_push(&s->first, samples[i]);
    s->phase = (s->phase + 1) % 4;
    if (s->phase % 2) continue;
    halfband_push(&s->second, halfband_out(&s->first));
    if (s->phase) continue;
    s->hop[s->hop_fill++] = halfband_out(&s->second);
    if (s->hop_fill < STRUM_HOP) continue;
    s->hop_fill = 0;
    if (!add_hop(s)) continue;
    // A knock or a button is over by now.
    if (mean_square(s->buf.samples, STRUM_WINDOW) < GATE) continue;
    verdict = judge(s, out);
    if (judged) *judged = true;
  }
  return verdict;
}
