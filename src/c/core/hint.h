// Tuning by feel: decides what the watch says by vibration, and when the
// microphone has to be ignored because the watch itself is buzzing.
//
// Short pulses mean higher, long ones lower, and one pulse more means far: a pulse
// that is not felt changes the distance, never the direction.
//
// Direction is repeated while the string rings. "In tune" is said once, and
// again only after a new pluck or once the string has left the zone. Far off,
// the nearest string of the tuning may be the wrong one (a B3 more than a whole
// tone flat is nearer to G3) and the hint would point the wrong way: say nothing.
// Only a string that comes from another tuning is expected far off, on one side:
// there the hints reach as far as that tuning, and a little beyond. This works as
// long as the string is still nearest to its own target when it starts to move,
// which the host tests check for every pair of tunings in the table.
//
// The motor hums at about 247 Hz, a B3, and is louder in the microphone than a
// ringing string, so it must never reach the detector. All times are counted in
// microphone frames of 20 ms: call hint_listen once for each.
//
// Portable C99: no Pebble headers, no libm, no allocation.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "tuning.h"

#define HINT_FRAME_MS 20
#define HINT_IN_TUNE_CENTS 5  // readings between two buzzes vary by up to 5 cents
#define HINT_LEAVE_CENTS 8    // after "in tune": how far off before giving a direction again
#define HINT_FAR_CENTS 50     // beyond this, "far": a bold turn is safe
#define HINT_MAX_CENTS 80     // no direction beyond this ...
#define HINT_MOVE_CENTS 30    // ... or this much beyond the string's place in another tuning
#define HINT_TAIL_MS 140      // the motor rings on after a buzz: ignore this too
#define HINT_GAP_MS 400       // rest between two patterns, or they run into one
#define HINT_PLUCK_MS 320     // rest after a pluck: a string starts a few cents sharp
#define HINT_MAX_SEGMENTS 21

typedef enum {
  HINT_NONE,
  HINT_HIGHER,
  HINT_LOWER,
  HINT_FAR_HIGHER,
  HINT_FAR_LOWER,
  HINT_IN_TUNE,
  HINT_KINDS
} Hint;

typedef enum {
  HINT_HEAR,    // use this frame
  HINT_IGNORE,  // the watch is buzzing: drop this frame
  HINT_RESUME,  // use this frame, the first after a buzz: call pitch_resume and steady_resume before
} HintEar;

typedef struct {
  uint8_t num_segments;                  // 0 for HINT_NONE
  uint32_t segments[HINT_MAX_SEGMENTS];  // ms: on, off, on, ... on
} HintPattern;

extern const HintPattern g_hint_patterns[HINT_KINDS];

typedef struct {
  bool told;    // has said "in tune", and the string is still there
  int string;   // for this one, -1 for none
  int deaf;     // frames left to ignore
  bool resume;  // the next frame heard is the first after a buzz
  int rest;     // frames left before the next hint
} HintState;

void hint_init(HintState *h);

// What to do with the next microphone frame.
HintEar hint_listen(HintState *h);

void hint_pluck(HintState *h);         // the detector reported an onset
void hint_rest(HintState *h, int ms);  // no hint for at least this long
void hint_cancel(HintState *h);        // the caller cut the buzz short
void hint_forget(HintState *h);        // the tuning changed: what was said no longer counts

// How far off, in cents, the string still gets a direction, when sharp or when flat.
int hint_limit(const Tuning *t, int string, bool sharp);

// The hint for a reading: `string` is its index in the tuning `t`, `cents` the
// offset from it (positive = sharp). Unless it is HINT_NONE, start its pattern at once.
Hint hint_next(HintState *h, const Tuning *t, int string, float cents);
