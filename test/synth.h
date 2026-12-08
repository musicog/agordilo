// Synthetic plucked-string signals for host tests (16 kHz, int16).
#pragma once

#include <stddef.h>
#include <stdint.h>

#define SYNTH_RATE 16000
#define SYNTH_MAX_HARM 16

typedef struct {
  double f0;                        // fundamental, Hz (after any detuning)
  int num_harm;                     // partials 1..num_harm (those above 7.5 kHz are dropped)
  double harm_amp[SYNTH_MAX_HARM];  // relative amplitude of partial k+1
  double decay_s;                   // 1/e amplitude decay time of the fundamental
  double decay_exp;                 // partial k decays with decay_s / k^decay_exp
  double inharm_b;                  // stiffness: f_k = k f0 sqrt(1 + B k^2)
  double attack_s;                  // noise burst at the pluck
  double attack_amp;                // its amplitude relative to the tone's peak
  double snr_db;                    // white noise vs the tone's initial RMS; <= 0: none
  double peak;                      // approximate tone peak, int16 units
  double start_s;                   // silence before the pluck
  uint32_t seed;
} Pluck;

// Fills the defaults: a bright banjo-like spectrum, 1 s decay, no noise.
void synth_default(Pluck *p, double f0);
// Profile with a fundamental weaker than the 2nd and 3rd partials.
void synth_weak_fundamental(Pluck *p);

// Adds (mixes) the pluck into out[0..n).
void synth_pluck_add(const Pluck *p, int16_t *out, size_t n);

// Karplus-Strong pluck with an integer delay line of length `delay`, mixed into
// out. Its fundamental is exactly SYNTH_RATE / (delay + 0.5) Hz.
void synth_karplus_add(int delay, double peak, double start_s, uint32_t seed,
                       int16_t *out, size_t n);

// White noise of the given RMS (int16 units), mixed into out.
void synth_noise_add(double rms, uint32_t seed, int16_t *out, size_t n);

double synth_karplus_hz(int delay);
