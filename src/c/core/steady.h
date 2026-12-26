// Decides which pitch estimates are worth showing: only a steady pitch counts.
//
// Speech glides, a plucked string does not. A reading needs STEADY_RUN valid
// estimates in a row within STEADY_CENTS of each other (160 ms at 50 a second).
//
// It then holds its octave until the next pluck. On a banjo tuned gDGBD, the
// open string an octave away rings along, and as the plucked string fades the
// detector can flip to it. Estimates an octave off the reading are folded back.
// If the other string is the one heard first, the reading stays with that one.
//
// After a gap (steady_resume) a shorter run will do, as long as it is near the
// held reading: the string is still ringing, and there is little time before it
// fades. Anything further off, or later, needs the full run. On recorded talking,
// a gap is followed by a false reading in 1-2 % of cases; 5-7 % without the limit.
//
// Portable C99: no Pebble headers, no libm, no allocation.
#pragma once

#include <stdbool.h>

#include "pitch.h"

#define STEADY_RUN 8
#define STEADY_CENTS 20       // the widest spread within a run
#define STEADY_FOLD_CENTS 50  // how far from an exact octave still counts as one
#define STEADY_SHORT_RUN 5    // the run needed after a gap ...
#define STEADY_NEAR_CENTS 150 // ... this close to the held reading ...
#define STEADY_SHORT_FOR 20   // ... within this many estimates of the gap

typedef struct {
  float run[STEADY_RUN];  // the latest estimates in a row, oldest first
  int count;
  float held_hz;  // the last reading since the pluck, 0 if none
  int short_left; // estimates left in which a short run will do
} SteadyPitch;

void steady_init(SteadyPitch *s);

// Call together with pitch_resume. Starts a new run and keeps the held reading.
void steady_resume(SteadyPitch *s);

// Takes one detector result. Returns true if it completes or continues a steady
// pitch; *hz is then the reading, the median of the last PITCH_SMOOTH estimates.
bool steady_add(SteadyPitch *s, const PitchResult *r, float *hz);
