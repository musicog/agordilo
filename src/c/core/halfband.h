// Half-band low-pass for halving the sample rate: windowed sinc (Blackman), 27 taps.
// At 16 kHz: -0.15 dB at 3 kHz, -6 dB at 4 kHz, below -35 dB from 5 kHz. Only the
// centre and odd taps are non-zero; listed in Q15 for offsets 0, 1, 3, ... 13.
// test/test_pitch.c checks the resulting pass- and stopband.
//
// In the header, so that the compiler can build it into the per-sample loops.
//
// Portable C99: no Pebble headers, no libm, no allocation.
#pragma once

#include <stdint.h>

#define HALFBAND_TAPS 27

// All zero to start with.
typedef struct {
  int16_t hist[2 * HALFBAND_TAPS];  // each sample is stored twice so a contiguous window always exists
  int pos;
} HalfBand;

static inline void halfband_push(HalfBand *h, int16_t sample) {
  if (++h->pos == HALFBAND_TAPS) h->pos = 0;
  h->hist[h->pos] = sample;
  h->hist[h->pos + HALFBAND_TAPS] = sample;
}

// The absolute values of all taps sum to 1.441, so a 32-bit accumulator cannot
// overflow (at most 1.441 * 2^30), but the output can exceed int16: saturate.
static inline int16_t halfband_out(const HalfBand *h) {
  static const int32_t centre = 16384;
  static const int32_t odd[7] = { 10244, -2953, 1314, -587, 233, -73, 13 };
  // The last HALFBAND_TAPS samples, oldest first.
  const int16_t *w = &h->hist[h->pos + 1];
  const int mid = HALFBAND_TAPS / 2;
  int32_t y = (1 << 14) + centre * w[mid];
  for (int k = 0; k < 7; k++) {
    const int off = 2 * k + 1;
    y += odd[k] * (w[mid - off] + w[mid + off]);
  }
  y >>= 15;  // arithmetic shift on every compiler we use
  if (y > INT16_MAX) y = INT16_MAX;
  if (y < INT16_MIN) y = INT16_MIN;
  return (int16_t)y;
}
