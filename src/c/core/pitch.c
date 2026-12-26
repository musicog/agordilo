#include "pitch.h"

#include <string.h>

// Half-band low-pass: windowed sinc (Blackman), 27 taps, -0.15 dB at 3 kHz,
// -6 dB at 4 kHz, below -35 dB from 5 kHz. Only the centre and odd taps are
// non-zero; listed in Q15 for offsets 0, 1, 3, ... 13. test/test_pitch.c checks
// the resulting pass- and stopband.
//
// The absolute values of all taps sum to 1.441, so a 32-bit accumulator cannot
// overflow (at most 1.441 * 2^30), but the output can exceed int16: saturate.
#define DECIM_MID 13
static const int32_t k_decim_centre = 16384;
static const int32_t k_decim_odd[7] = { 10244, -2953, 1314, -587, 233, -73, 13 };

#define FLOOR_RISE 1.0116f   // per 20 ms hop: 0.05 dB
#define SEARCH_MARGIN 1.06f  // search a semitone beyond the reported range
#define FULL_SCALE_SQ 1073741824.0f  // 32768^2
#define BUF_START (2 * PITCH_SPAN)
#define BUF_CAP (2 * (PITCH_SPAN + PITCH_HOP))

static float sqrt_pos(float x) {
  if (x <= 0.0f) {
    return 0.0f;
  }
  float r = x > 1.0f ? x : 1.0f;
  for (int i = 0; i < 40; i++) {
    const float next = 0.5f * (r + x / r);
    if (next >= r) {
      break;
    }
    r = next;
  }
  return r;
}

void pitch_default_config(PitchConfig *cfg) {
  cfg->min_hz = 80.0f;
  cfg->max_hz = 700.0f;
  cfg->yin_threshold = 0.2f;
  cfg->submultiple_margin = 0.1f;
  cfg->min_confidence = 0.8f;
  cfg->min_snr = 16.0f;       // 12 dB above the tracked background
  cfg->gate_rms = 0.001f;     // -60 dBFS: saves work in silence; check against the real mic
  cfg->onset_ratio = 2.0f;    // +3 dB from one 20 ms hop to the next
  cfg->holdoff_hops = 3;      // 60 ms
}

void pitch_init(PitchDetector *d, const PitchConfig *cfg) {
  memset(d, 0, sizeof(*d));
  d->cfg = *cfg;
  if (d->cfg.min_hz < PITCH_FLOOR_HZ) d->cfg.min_hz = PITCH_FLOOR_HZ;
  if (d->cfg.max_hz > 1000.0f) d->cfg.max_hz = 1000.0f;
  d->tau_min = (int)(PITCH_RATE / (d->cfg.max_hz * SEARCH_MARGIN));
  if (d->tau_min < 2) d->tau_min = 2;
  const float tmax = PITCH_RATE * SEARCH_MARGIN / d->cfg.min_hz;
  d->tau_max = (int)tmax + ((float)(int)tmax < tmax ? 1 : 0);
  if (d->tau_max > PITCH_TAU_MAX) d->tau_max = PITCH_TAU_MAX;
  d->noise_floor = 1.0f;  // falls to the first quiet hop
  d->fill = BUF_START;  // start with silence: first analysis after one hop
}

void pitch_resume(PitchDetector *d) {
  memset(d->hist, 0, sizeof(d->hist));
  memset(d->f16, 0, sizeof(d->f16));
  d->fill = BUF_START;
  d->num_recent = 0;
  d->holdoff = 0;
  d->settling = PITCH_SETTLE_HOPS;  // prev_energy stays: the level before the gap
}

static int16_t lowpass(const PitchDetector *d) {
  // Contiguous window of the last PITCH_DECIM_TAPS input samples, oldest first.
  const int16_t *w = &d->hist[d->hist_pos + 1];
  int32_t y = (1 << 14) + k_decim_centre * w[DECIM_MID];
  for (int k = 0; k < 7; k++) {
    const int off = 2 * k + 1;
    y += k_decim_odd[k] * (w[DECIM_MID - off] + w[DECIM_MID + off]);
  }
  y >>= 15;  // arithmetic shift on every compiler we use
  if (y > INT16_MAX) y = INT16_MAX;
  if (y < INT16_MIN) y = INT16_MIN;
  return (int16_t)y;
}

// Median of n <= PITCH_SMOOTH values (insertion sort on a copy).
float pitch_median(const float *v, int n) {
  float t[PITCH_SMOOTH];
  for (int i = 0; i < n; i++) {
    int j = i;
    for (; j > 0 && t[j - 1] > v[i]; j--) t[j] = t[j - 1];
    t[j] = v[i];
  }
  return (n & 1) ? t[n / 2] : 0.5f * (t[n / 2 - 1] + t[n / 2]);
}

// Vertex offset of the parabola through (-1, a), (0, b), (1, c), in [-1, 1].
static float parabola(float a, float b, float c) {
  const float denom = a - 2.0f * b + c;
  if (denom <= 0.0f) return 0.0f;
  float delta = 0.5f * (a - c) / denom;
  if (delta > 1.0f) delta = 1.0f;
  if (delta < -1.0f) delta = -1.0f;
  return delta;
}

// Difference function: the sum over n terms, `step` samples apart, of the squared
// difference between x and x delayed by `lag` samples. A single square can reach
// 65535^2, just under 2^32, so both the product and the sum are 64-bit (one
// SMLAL instruction on the watch).
static float diff_sum(const int16_t *x, int lag, int n, int step) {
  const int16_t *y = x + lag;
  int64_t s = 0;
  for (; n > 0; n--) {
    const int32_t e = *x - *y;
    s += (int64_t)e * e;
    x += step;
    y += step;
  }
  return (float)s;
}

// On the filtered 16 kHz signal, over the same 32 ms as the coarse search.
static float diff16(const int16_t *x, int lag) {
  return diff_sum(x, lag, 2 * PITCH_WINDOW, 1);
}

// YIN steps 3 and 4: cumulative mean normalised difference, then the first
// dip under the absolute threshold, followed down to its minimum. Leaves the
// periodicity 1 - CMND in d->norm (higher is better). Returns -1 if no dip.
static int pick_yin(PitchDetector *d) {
  float *cmnd = d->norm;
  const float *df = d->diff;
  float running = 0.0f;
  for (int tau = 1; tau <= d->tau_max; tau++) {
    running += df[tau];
    cmnd[tau] = running > 0.0f ? df[tau] * (float)tau / running : 1.0f;
  }
  for (int tau = d->tau_min; tau <= d->tau_max; tau++) {
    if (cmnd[tau] < d->cfg.yin_threshold) {
      while (tau + 1 <= d->tau_max && cmnd[tau + 1] < cmnd[tau]) tau++;
      for (int t = 1; t <= d->tau_max; t++) cmnd[t] = 1.0f - cmnd[t];
      return tau;
    }
  }
  return -1;
}

// Returns the estimate in Hz (0 if none) and the periodicity through *conf.
static float estimate(PitchDetector *d, float *conf) {
  const int W = PITCH_WINDOW;
  const int tmax = d->tau_max;
  // x is the filtered 16 kHz signal; x[2j] is the 8 kHz signal.
  const int16_t *x = d->f16 + BUF_START - 2 * (W + tmax + 2);

  // Coarse: difference function at 8 kHz, up to tmax + 1.
  for (int tau = 1; tau <= tmax + 1; tau++) d->diff[tau] = diff_sum(x, 2 * tau, W, 2);
  int tau = pick_yin(d);
  if (tau < 0) {
    *conf = 0.0f;
    return 0.0f;
  }
  // Noise flattens the dips, and a multiple of the period can cross the
  // threshold first. Prefer the shortest sub-multiple whose periodicity is
  // nearly as good: tau / 4, then / 3, then / 2.
  const float *p = d->norm;
  for (int k = 4; k >= 2; k--) {
    const int c = (tau + k / 2) / k;
    if (c - 1 < d->tau_min) continue;
    int best = c;
    for (int t = c - 1; t <= c + 1; t++) {
      if (p[t] > p[best]) best = t;
    }
    if (p[best] >= p[tau] - d->cfg.submultiple_margin && p[best] >= p[best - 1] &&
        p[best] >= p[best + 1]) {
      tau = best;
      break;
    }
  }
  const float c = d->norm[tau];
  *conf = c < 0.0f ? 0.0f : (c > 1.0f ? 1.0f : c);
  const float coarse = (float)tau + parabola(d->diff[tau - 1], d->diff[tau], d->diff[tau + 1]);

  // Fine: the same minimum on the 16 kHz signal, where parabolic
  // interpolation is far less biased by the upper partials.
  int lag = (int)(2.0f * coarse + 0.5f);
  const int lag_max = 2 * tmax + 3;  // x holds 2W + lag_max samples
  if (lag < 2) lag = 2;
  if (lag > lag_max - 1) lag = lag_max - 1;
  float a = diff16(x, lag - 1), b = diff16(x, lag), cc = diff16(x, lag + 1);
  for (int step = 0; step < 2; step++) {  // walk to the local minimum
    if (a < b && lag - 1 > 1) {
      lag--; cc = b; b = a; a = diff16(x, lag - 1);
    } else if (cc < b && lag + 1 < lag_max) {
      lag++; a = b; b = cc; cc = diff16(x, lag + 1);
    } else {
      break;
    }
  }
  return PITCH_INPUT_RATE / ((float)lag + parabola(a, b, cc));
}

static void analyse(PitchDetector *d) {
  PitchResult r;
  memset(&r, 0, sizeof(r));

  // Hop energy from the newest 20 ms at 8 kHz.
  const int16_t *hop = d->f16 + BUF_START - 2 * PITCH_HOP;
  int64_t sum = 0;
  for (int i = 0; i < 2 * PITCH_HOP; i += 2) sum += (int32_t)hop[i] * hop[i];
  const float energy = (float)sum * (1.0f / (PITCH_HOP * FULL_SCALE_SQ));  // full scale = 1
  r.level = sqrt_pos(energy);

  if (d->settling > 0) {
    d->settling--;
    d->last = r;
    return;
  }

  const bool gate = energy >= d->cfg.gate_rms * d->cfg.gate_rms;
  r.onset = gate && energy > d->cfg.onset_ratio * d->prev_energy;
  d->prev_energy = energy;
  // Background level: follows quiet hops down at once, creeps up ~2.5 dB/s.
  d->noise_floor = energy < d->noise_floor ? energy : d->noise_floor * FLOOR_RISE;
  const bool clear = energy >= d->cfg.min_snr * d->noise_floor;

  if (r.onset) {
    d->holdoff = d->cfg.holdoff_hops;
    d->num_recent = 0;
  }
  if (!gate) {  // nothing to hear: skip the analysis entirely
    d->num_recent = 0;
    d->holdoff = 0;
    d->last = r;
    return;
  }

  r.raw_hz = estimate(d, &r.confidence);
  const bool settled = d->holdoff == 0;
  if (d->holdoff > 0) d->holdoff--;

  if (settled && clear && r.raw_hz > 0.0f && r.confidence >= d->cfg.min_confidence &&
      r.raw_hz >= d->cfg.min_hz && r.raw_hz <= d->cfg.max_hz) {
    if (d->num_recent == PITCH_SMOOTH) {
      memmove(d->recent, d->recent + 1, (PITCH_SMOOTH - 1) * sizeof(float));
      d->num_recent--;
    }
    d->recent[d->num_recent++] = r.raw_hz;
    r.hz = pitch_median(d->recent, d->num_recent);
    r.valid = true;
  }
  d->last = r;
}

int pitch_process(PitchDetector *d, const int16_t *samples, size_t n, PitchResult *out) {
  int analyses = 0;
  bool onset = false;
  for (size_t i = 0; i < n; i++) {
    if (++d->hist_pos == PITCH_DECIM_TAPS) d->hist_pos = 0;
    d->hist[d->hist_pos] = samples[i];
    d->hist[d->hist_pos + PITCH_DECIM_TAPS] = samples[i];
    d->f16[d->fill++] = lowpass(d);
    if (d->fill == BUF_CAP) {
      memmove(d->f16, d->f16 + 2 * PITCH_HOP, BUF_START * sizeof(d->f16[0]));
      d->fill = BUF_START;
      analyse(d);
      analyses++;
      onset = onset || d->last.onset;
    }
  }
  if (out && analyses > 0) {
    *out = d->last;
    out->onset = onset;
  }
  return analyses;
}
