#include "synth.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static uint32_t xorshift(uint32_t *s) {
  uint32_t x = *s ? *s : 0x9e3779b9u;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  return *s = x;
}

static double uniform(uint32_t *s) {  // (0, 1)
  return ((double)xorshift(s) + 0.5) / 4294967296.0;
}

static double gauss(uint32_t *s) {
  return sqrt(-2.0 * log(uniform(s))) * cos(2.0 * M_PI * uniform(s));
}

static void mix(int16_t *out, size_t i, double v) {
  double r = out[i] + v;
  if (r > 32767.0) r = 32767.0;
  if (r < -32768.0) r = -32768.0;
  out[i] = (int16_t)lrint(r);
}

void synth_default(Pluck *p, double f0) {
  static const double bright[] = { 1.0, 0.9, 0.7, 0.6, 0.5, 0.4, 0.35, 0.3, 0.25, 0.2, 0.15, 0.1 };
  memset(p, 0, sizeof(*p));
  p->f0 = f0;
  p->num_harm = (int)(sizeof(bright) / sizeof(bright[0]));
  memcpy(p->harm_amp, bright, sizeof(bright));
  p->decay_s = 1.0;
  p->decay_exp = 0.7;
  p->inharm_b = 2e-5;  // thin banjo strings; test_inharmonicity covers stiffer
  p->attack_s = 0.02;
  p->attack_amp = 0.5;
  p->snr_db = 0.0;
  p->peak = 8000.0;
  p->start_s = 0.1;
  p->seed = 12345;
}

void synth_weak_fundamental(Pluck *p) {
  static const double weak[] = { 0.3, 1.0, 0.8, 0.5, 0.45, 0.3, 0.25, 0.2, 0.15, 0.1 };
  p->num_harm = (int)(sizeof(weak) / sizeof(weak[0]));
  memset(p->harm_amp, 0, sizeof(p->harm_amp));
  memcpy(p->harm_amp, weak, sizeof(weak));
}

void synth_pluck_add(const Pluck *p, int16_t *out, size_t n) {
  uint32_t seed = p->seed;
  double freq[SYNTH_MAX_HARM], phase[SYNTH_MAX_HARM], tau[SYNTH_MAX_HARM];
  double sum_abs = 0.0, sum_sq = 0.0;
  for (int k = 0; k < p->num_harm; k++) {
    const double kk = k + 1;
    freq[k] = kk * p->f0 * sqrt(1.0 + p->inharm_b * kk * kk);
    phase[k] = 2.0 * M_PI * uniform(&seed);
    tau[k] = p->decay_s / pow(kk, p->decay_exp);
    if (freq[k] < 7500.0) {
      sum_abs += p->harm_amp[k];
      sum_sq += p->harm_amp[k] * p->harm_amp[k];
    }
  }
  const double scale = p->peak / (0.6 * sum_abs);  // random phases rarely add fully
  const double tone_rms = scale * sqrt(sum_sq / 2.0);
  const size_t start = (size_t)(p->start_s * SYNTH_RATE);
  const size_t attack_n = (size_t)(p->attack_s * SYNTH_RATE);
  const double noise_rms = p->snr_db > 0.0 ? tone_rms / pow(10.0, p->snr_db / 20.0) : 0.0;

  for (size_t i = 0; i < n; i++) {
    double v = 0.0;
    if (i >= start) {
      const double t = (double)(i - start) / SYNTH_RATE;
      for (int k = 0; k < p->num_harm; k++) {
        if (freq[k] >= 7500.0) continue;
        v += p->harm_amp[k] * exp(-t / tau[k]) * sin(2.0 * M_PI * freq[k] * t + phase[k]);
      }
      v *= scale;
      if (i - start < attack_n) {
        const double env = 1.0 - (double)(i - start) / attack_n;
        v += p->attack_amp * p->peak * env * (2.0 * uniform(&seed) - 1.0);
      }
    }
    if (noise_rms > 0.0) v += noise_rms * gauss(&seed);
    mix(out, i, v);
  }
}

double synth_karplus_hz(int delay) { return (double)SYNTH_RATE / (delay + 0.5); }

void synth_karplus_add(int delay, double peak, double start_s, uint32_t seed,
                       int16_t *out, size_t n) {
  double *line = calloc((size_t)delay, sizeof(double));
  double mean = 0.0;
  for (int i = 0; i < delay; i++) mean += line[i] = 2.0 * uniform(&seed) - 1.0;
  // A real string has no DC; in this loop DC would outlast the fundamental.
  mean /= delay;
  for (int i = 0; i < delay; i++) line[i] -= mean;
  const size_t start = (size_t)(start_s * SYNTH_RATE);
  // y[n] = g/2 (y[n-L] + y[n-L-1]): delay L + 1/2 samples at every frequency.
  const double g = 0.996;
  double prev = line[delay - 1];
  int pos = 0;
  for (size_t i = start; i < n; i++) {
    const double cur = line[pos];
    const double next = 0.5 * g * (cur + prev);
    prev = cur;
    line[pos] = next;
    pos = (pos + 1) % delay;
    mix(out, i, peak * 0.7 * cur);
  }
  free(line);
}

void synth_noise_add(double rms, uint32_t seed, int16_t *out, size_t n) {
  for (size_t i = 0; i < n; i++) mix(out, i, rms * gauss(&seed));
}
