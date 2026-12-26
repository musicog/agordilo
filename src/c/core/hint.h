// Tuning by feel: decides what the watch says by vibration, and when the
// microphone has to be ignored because the watch itself is buzzing.
//
// Direction is repeated while the string rings. "In tune" is said once, and
// again only after a new pluck or once the string has left the zone. Far off,
// the nearest string of the tuning may be the wrong one (a B3 a whole tone flat
// is nearer to G3) and the hint would point the wrong way: say nothing.
//
// The motor hums at about 247 Hz, a B3, and is louder in the microphone than a
// ringing string, so it must never reach the detector. All times are counted in
// microphone frames of 20 ms: call hint_listen once for each.
//
// Portable C99: no Pebble headers, no libm, no allocation.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define HINT_FRAME_MS 20
#define HINT_IN_TUNE_CENTS 5  // readings between two buzzes vary by up to 5 cents
#define HINT_LEAVE_CENTS 8    // after "in tune": how far off before giving a direction again
#define HINT_MAX_CENTS 80
#define HINT_TAIL_MS 140      // the motor rings on after a buzz: ignore this too
#define HINT_GAP_MS 400       // rest between two patterns, or they run into one
#define HINT_PLUCK_MS 320     // rest after a pluck: a string starts a few cents sharp
#define HINT_MAX_SEGMENTS 21

typedef enum { HINT_NONE, HINT_HIGHER, HINT_LOWER, HINT_IN_TUNE, HINT_KINDS } Hint;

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

// The hint for a reading: `string` is its index in the tuning, `cents` the offset
// from it (positive = sharp). Unless it is HINT_NONE, start its pattern at once.
Hint hint_next(HintState *h, int string, float cents);
