// Streaming pitch detector for plucked strings.
//
// Feed it the watch microphone's 16 kHz signed 16-bit mono PCM in any chunk
// size. It low-pass filters (half-band FIR), runs a coarse period search on the
// signal decimated to 8 kHz once per 20 ms (one 320-sample microphone frame),
// then refines the period on the filtered 16 kHz signal.
//
// The period search is YIN (de Cheveigne & Kawahara, "YIN, a fundamental
// frequency estimator for speech and music", JASA 111(4), 2002), implemented
// from the paper, plus a preference for sub-multiples of the chosen period to
// avoid octave-down errors in noise.
//
// The per-sample work (filter, hop energy, difference functions) is integer:
// the Pebble SDK builds without hardware floating point. Only the few hundred
// operations per analysis that follow are float.
//
// Portable C99: no Pebble headers, no libm, no allocation.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "halfband.h"

#define PITCH_INPUT_RATE 16000
#define PITCH_RATE 8000                     // coarse search rate (2:1 decimation)
#define PITCH_HOP 160                       // 8 kHz samples per analysis (20 ms)
#define PITCH_WINDOW 256                    // integration window at 8 kHz (32 ms)
#define PITCH_TAU_MAX 120                   // longest lag at 8 kHz: 66.7 Hz
#define PITCH_FLOOR_HZ 71.0f                // lowest min_hz: PITCH_TAU_MAX less a 6% search margin
#define PITCH_SPAN (PITCH_WINDOW + PITCH_TAU_MAX + 2)
#define PITCH_SMOOTH 5                      // readings in the median (100 ms)
#define PITCH_BEFORE_HOPS 5                 // a pluck is louder than all of these (100 ms)
#define PITCH_SETTLE_HOPS 2                 // hops after a gap whose analysis would span it

typedef struct {
  float min_hz;          // reported range; min_hz >= PITCH_FLOOR_HZ
  float max_hz;          // max_hz <= 1000
  float yin_threshold;   // absolute threshold on the normalised difference
  float submultiple_margin;  // take period/k if its periodicity is within this
  float min_confidence;  // readings below this are not valid
  float min_snr;         // hop power over the tracked background needed for a reading
  float gate_rms;        // hop RMS (full scale = 1) below which nothing is analysed
  float onset_ratio;     // hop energy over the loudest of the last 100 ms (power ratio) that counts as a pluck
  int holdoff_hops;      // hops to ignore after a pluck (attack transient)
} PitchConfig;

typedef struct {
  bool valid;        // hz is a reading worth showing
  bool onset;        // a new pluck started during this call
  float hz;          // median of the last PITCH_SMOOTH valid estimates since the pluck
  float raw_hz;      // this analysis' estimate, 0 if none
  float confidence;  // periodicity at the chosen lag, 0..1
  float level;       // RMS of the latest hop, full scale = 1
} PitchResult;

typedef struct {
  PitchConfig cfg;
  int tau_min, tau_max;
  HalfBand lowpass;
  // filtered 16 kHz signal in input units, newest last; the 8 kHz signal is
  // every second sample
  int16_t f16[2 * (PITCH_SPAN + PITCH_HOP)];
  int fill;
  float diff[PITCH_TAU_MAX + 2];  // difference function at 8 kHz, input units squared
  float norm[PITCH_TAU_MAX + 2];  // periodicity, 1 - CMND (higher is better)
  float before[PITCH_BEFORE_HOPS];  // energy of the latest hops, in a ring
  int before_at;
  float noise_floor;
  int holdoff;
  int settling;  // hops left to skip after pitch_resume
  float recent[PITCH_SMOOTH];
  int num_recent;
  PitchResult last;
} PitchDetector;

void pitch_default_config(PitchConfig *cfg);
void pitch_init(PitchDetector *d, const PitchConfig *cfg);

// Consumes n samples. Returns the number of analyses run (normally 0 or 1 for
// a 320-sample frame); *out then holds the latest result, with onset set if
// any analysis in this call saw a pluck. out may be NULL.
int pitch_process(PitchDetector *d, const int16_t *samples, size_t n, PitchResult *out);

// Call before the first samples after a gap in the audio, e.g. when the watch's
// own vibration was left out. Forgets the old audio and gives no reading until
// the analysis sees only new audio (the third hop). The level is then compared
// with the one before the gap: a ringing string only fades, so a clear rise
// means a pluck during the gap and is reported as an onset.
void pitch_resume(PitchDetector *d);

// Median of 1 <= n <= PITCH_SMOOTH values.
float pitch_median(const float *v, int n);
