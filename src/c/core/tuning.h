// Tunings, note names and cents arithmetic.
// Portable C99: no Pebble headers, no libm.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define TUNING_MAX_STRINGS 5
#define TUNING_DEFAULT_A4_HZ 440.0f

// A tuning lists its strings in the order a banjo player writes them:
// 5th (short drone) string first, 1st string last, e.g. gDGBD.
typedef struct {
  const char *name;                  // "Open G"
  const char *spelling;              // "gDGBD"
  uint8_t num_strings;
  uint8_t midi[TUNING_MAX_STRINGS];  // MIDI note numbers, 69 = A4
} Tuning;

extern const Tuning g_tunings[];
extern const int g_num_tunings;

// 2^x and log2(x) without libm. Accurate to well under 0.01 cent over
// the range the tuner needs (log2: x > 0; exp2: |x| < 30).
float tuning_exp2(float x);
float tuning_log2(float x);

float tuning_midi_to_hz(float midi, float a4_hz);
float tuning_cents(float hz, float ref_hz);

// Index of the string whose target pitch is nearest to hz (in cents),
// and the offset from it in cents (positive = sharp). -1 if hz <= 0.
int tuning_nearest_string(const Tuning *t, float hz, float a4_hz, float *cents_out);

// Index in g_tunings of the tuning with these notes, -1 if there is none.
int tuning_find(const uint8_t *midi, int num_strings);

// Writes the note as players write it for this string, e.g. "D", or "f#" for the
// short 5th string, into buf (at least 3 bytes).
void tuning_letter(const Tuning *t, int string, int midi, char *buf);

// Writes e.g. "G4" or "C#3" into buf (at least 5 bytes).
void tuning_note_name(int midi, char *buf);
