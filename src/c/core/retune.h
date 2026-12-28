// Retuning: the way from the tuning a banjo is in to another one.
//
// Knows where each string is, so it can tell which one is meant when a string is
// still far from its target. The nearest target may be the wrong one: on the way from
// open D to open G, the 2nd string starts at A3, as near to the 3rd string's G3 as to
// its own B3. So take the string whose way from its old place to its target comes
// nearest to the pitch. For strings with nowhere to go, that is the nearest target.
//
// Halfway between two strings that can still be the wrong one, and a direction for it
// would lead away from the target. So a string is only sure when it is near its way,
// or when all others are clearly farther off. Farther out there is no other limit: a
// player who gets no answer has to guess, and guesses wrong half the time.
//
// A string arrives when it is first in tune. Once all have arrived, every string is
// to be checked, because turning one peg shifts the others a little.
//
// Portable C99: no Pebble headers, no libm, no allocation.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "tuning.h"

#define RETUNE_NEAR_CENTS 80    // this near to its way, it is that string
#define RETUNE_CLEAR_CENTS 40   // or if every other string is this much farther off

typedef struct {
  const Tuning *to;
  uint8_t place[TUNING_MAX_STRINGS];  // the note each string is at, as far as is known (MIDI)
  bool tuned[TUNING_MAX_STRINGS];     // in tune when last heard; cleared when the check begins
  bool active;  // from the choice of a new tuning until all strings are checked
  bool heard;   // a string was heard since then: the places are more than an assumption
} Retune;

// The banjo is in this tuning: nothing to do.
void retune_init(Retune *r, const Tuning *t);

// Go to this tuning, from wherever the strings are.
void retune_begin(Retune *r, const Tuning *to);

// Go on with a retune to this tuning that was broken off with the strings at `place`.
void retune_resume(Retune *r, const Tuning *to, const uint8_t *place);

// How many semitones the string has to go, positive = up; 0 once it has arrived.
int retune_steps(const Retune *r, int string);

bool retune_arrived(const Retune *r);  // all strings have: what is left is the check
bool retune_checked(const Retune *r);  // ... and all of them are in tune

// Which string this is, its offset from the target in cents (positive = sharp), and
// whether that is sure enough for a direction. -1 if hz <= 0.
int retune_string(const Retune *r, float hz, float a4_hz, float *cents_out, bool *sure_out);

// Takes note of a reading. Returns true if that changed what is left to do.
bool retune_reading(Retune *r, int string, float cents);
