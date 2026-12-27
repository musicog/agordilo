// Which tuning is the banjo in? Listens for a strum of all open strings and says
// which of the known tunings explains it best, or that it is not sure. What to do
// with the answer is up to the caller.
//
// One spectrum of half a second, starting shortly after the strum. Two things count
// for a tuning: how much of the peaks its strings explain with their first partials,
// and how clearly a string shows at a partial that no other string of the tuning has.
// (One an octave above another has none, so there any of its first three counts.)
// Tunings are compared in pairs, by the strings in which they differ: often only one,
// which would hardly count among five.
//
// All strings must be there. One with a single partial of its own may still not show it:
// in open G, the 3rd string has only its fundamental, and that is often lost on the way
// to the wrist. Such a string is there if any of its first three partials is.
//
// The limits were chosen on nine strums recorded with the watch, three in each of
// open G, sawmill and double C, and on simulated ones. The verdict on the real ones
// stays the same if the window starts anywhere from 40 to 400 ms after the strum.
//
// The per-sample work and the Fourier transform are integer: the Pebble SDK builds
// without hardware floating point.
//
// Portable C99: no Pebble headers, no libm, no allocation. StrumListener is about
// 23 KB, so do not put it on the stack.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "halfband.h"
#include "tuning.h"

#define STRUM_RATE 4000        // Hz, after halving the microphone's 16 kHz twice
#define STRUM_HOP 80           // samples at that rate per 20 ms microphone frame
#define STRUM_SKIP_HOPS 4      // from the start of the strum to that of the window (80 ms)
#define STRUM_WINDOW_HOPS 25   // 0.5 s: a shorter one took a slow strum for another tuning
#define STRUM_WINDOW (STRUM_WINDOW_HOPS * STRUM_HOP)
#define STRUM_FFT 4096         // the window, filled up with zeros
#define STRUM_BEFORE 3         // hops a sudden sound is compared with
#define STRUM_MAX_PEAKS 64
#define STRUM_MAX_TUNINGS 16

typedef enum {
  STRUM_NOTHING,  // nothing to say yet, or a sound that was no strum
  STRUM_UNSURE,   // something like a strum, but no tuning fits it clearly
  STRUM_FOUND,    // `best` is the tuning
} StrumVerdict;

typedef struct {
  int best, second;  // indices into the tunings; second is -1 if there is only one
  float explained;   // the share of the peaks that `best` explains, 0..1
  float margin;      // its lead over `second`, the tuning that comes closest to it
  float weakest;     // the least of `there` for the strings of `best`, 0..1
} StrumResult;

typedef struct {
  int bin;
  float cents;   // above MIDI note 0
  float weight;  // 0..1
} StrumPeak;

typedef struct {
  float explained;
  float shows[TUNING_MAX_STRINGS];  // how clearly each string shows, 0..1
  float there[TUNING_MAX_STRINGS];  // the same, for the check that no string is missing
} StrumFit;

typedef struct {
  const Tuning *tunings;
  int num_tunings;
  float a4_hz;
  HalfBand first, second;  // 16 to 8 kHz, 8 to 4 kHz
  unsigned phase;          // input samples so far, modulo 4
  int16_t hop[STRUM_HOP];
  int hop_fill;
  float before[STRUM_BEFORE];  // mean square of the latest hops, newest last
  int since;                   // hops since the sudden sound began, -1 if none
  int16_t sine[STRUM_FFT / 4 + 1];  // a quarter of the circle, Q15
  union {
    int16_t samples[STRUM_WINDOW];  // while listening
    int16_t level[STRUM_WINDOW];    // while judging: the spectrum in 1/64 dB
  } buf;
  int32_t fft[STRUM_FFT];
  StrumPeak peaks[STRUM_MAX_PEAKS];  // of the latest sound judged
  int num_peaks;
  StrumFit fits[STRUM_MAX_TUNINGS];
} StrumListener;

// `tunings` must stay in place while listening; at most STRUM_MAX_TUNINGS are used.
void strum_init(StrumListener *s, const Tuning *tunings, int num_tunings, float a4_hz);

// Consumes n samples of 16 kHz microphone sound. Anything but STRUM_NOTHING is said
// once per strum, about 0.6 s after it, and *out then holds the details. If *judged
// is not NULL, it tells whether a sound was judged in this call, whatever the verdict.
StrumVerdict strum_process(StrumListener *s, const int16_t *samples, size_t n, StrumResult *out,
                           bool *judged);
