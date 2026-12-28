#include "tuning.h"

#include <stddef.h>
#include <string.h>

const Tuning g_tunings[] = {
  { "Open G",   "gDGBD", 5, { 67, 50, 55, 59, 62 } },
  { "Sawmill",  "gDGCD", 5, { 67, 50, 55, 60, 62 } },
  { "Double C", "gCGCD", 5, { 67, 48, 55, 60, 62 } },
};
const int g_num_tunings = (int)(sizeof(g_tunings) / sizeof(g_tunings[0]));

#define LN2 0.69314718f
#define SQRT2 1.41421356f
#define SQRT1_2 0.70710678f

float tuning_log2(float x) {
  if (x <= 0.0f) {
    return -1000.0f;
  }
  int e = 0;
  while (x >= SQRT2) { x *= 0.5f; e++; }
  while (x < SQRT1_2) { x *= 2.0f; e--; }
  // ln(x) = 2 atanh(z), z = (x-1)/(x+1), |z| <= 0.172 here.
  const float z = (x - 1.0f) / (x + 1.0f);
  const float z2 = z * z;
  const float s = z * (1.0f + z2 * (1.0f / 3 + z2 * (1.0f / 5 + z2 * (1.0f / 7 + z2 * (1.0f / 9)))));
  return (float)e + 2.0f * s / LN2;
}

float tuning_exp2(float x) {
  int n = (int)x;
  if ((float)n > x) {
    n--;  // floor for negative x
  }
  const float t = (x - (float)n) * LN2;  // 0 <= t < ln 2
  // Taylor series of e^t to t^8; truncation error < 1.1e-7 relative.
  float r = 1.0f + t * (1.0f + t * (1.0f / 2 + t * (1.0f / 6 + t * (1.0f / 24 +
            t * (1.0f / 120 + t * (1.0f / 720 + t * (1.0f / 5040 + t * (1.0f / 40320))))))));
  for (; n > 0; n--) r *= 2.0f;
  for (; n < 0; n++) r *= 0.5f;
  return r;
}

float tuning_midi_to_hz(float midi, float a4_hz) {
  return a4_hz * tuning_exp2((midi - 69.0f) / 12.0f);
}

float tuning_cents(float hz, float ref_hz) {
  return 1200.0f * tuning_log2(hz / ref_hz);
}

int tuning_nearest_string(const Tuning *t, float hz, float a4_hz, float *cents_out) {
  if (hz <= 0.0f || t == NULL || t->num_strings == 0) {
    return -1;
  }
  int best = -1;
  float best_cents = 0.0f;
  for (int i = 0; i < t->num_strings; i++) {
    const float c = tuning_cents(hz, tuning_midi_to_hz((float)t->midi[i], a4_hz));
    if (best < 0 || (c < 0 ? -c : c) < (best_cents < 0 ? -best_cents : best_cents)) {
      best = i;
      best_cents = c;
    }
  }
  if (cents_out) {
    *cents_out = best_cents;
  }
  return best;
}

int tuning_find(const uint8_t *midi, int num_strings) {
  for (int i = 0; i < g_num_tunings; i++) {
    const Tuning *t = &g_tunings[i];
    if (t->num_strings == num_strings && memcmp(t->midi, midi, (size_t)num_strings) == 0) return i;
  }
  return -1;
}

void tuning_letter(const Tuning *t, int string, int midi, char *buf) {
  char name[8];
  tuning_note_name(midi, name);
  int n = 0;
  buf[n++] = t->spelling[string] >= 'a' ? (char)(name[0] + 'a' - 'A') : name[0];
  if (name[1] == '#') buf[n++] = '#';
  buf[n] = '\0';
}

void tuning_note_name(int midi, char *buf) {
  static const char *const names[12] = {
    "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
  };
  if (midi < 12) midi = 12;
  if (midi > 119) midi = 119;
  const char *n = names[midi % 12];
  int i = 0;
  while (*n) buf[i++] = *n++;
  buf[i++] = (char)('0' + midi / 12 - 1);
  buf[i] = '\0';
}
