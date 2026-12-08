#include <math.h>
#include <string.h>

#include "check.h"
#include "tuning.h"

void test_tuning(void) {
  // exp2 / log2 against libm.
  double worst_log = 0.0, worst_exp = 0.0;
  for (double x = 1.0; x < 5000.0; x *= 1.0137) {
    const double e = fabs(tuning_log2((float)x) - log2(x));
    if (e > worst_log) worst_log = e;
  }
  for (double x = -6.0; x < 6.0; x += 0.0137) {
    const double e = fabs(tuning_exp2((float)x) / exp2(x) - 1.0);
    if (e > worst_exp) worst_exp = e;
  }
  // 1e-5 in log2 is 0.012 cent; 1e-6 relative is 0.002 cent.
  CHECK(worst_log < 1e-5, "log2 worst error %g", worst_log);
  CHECK(worst_exp < 1e-6, "exp2 worst relative error %g", worst_exp);

  CHECK_NEAR(tuning_midi_to_hz(69, 440.0f), 440.0, 1e-3, "A4");
  CHECK_NEAR(tuning_midi_to_hz(60, 440.0f), 261.6256, 1e-3, "C4");
  CHECK_NEAR(tuning_midi_to_hz(50, 440.0f), 146.8324, 1e-3, "D3");
  CHECK_NEAR(tuning_midi_to_hz(67, 432.0f), 384.8682, 1e-3, "G4 at A4=432");
  CHECK_NEAR(tuning_cents(441.0f, 440.0f), 3.9302, 0.01, "cents");
  CHECK_NEAR(tuning_cents(440.0f * 0.5f, 440.0f), -1200.0, 0.01, "octave down");

  // Tunings are spelled 5th string first.
  CHECK(g_num_tunings >= 3, "tunings %d", g_num_tunings);
  const Tuning *g = &g_tunings[0];
  CHECK(strcmp(g->spelling, "gDGBD") == 0, "open G first, got %s", g->spelling);
  for (int t = 0; t < g_num_tunings; t++) {
    const Tuning *tu = &g_tunings[t];
    CHECK((int)strlen(tu->spelling) == tu->num_strings, "%s spelling length", tu->name);
    for (int s = 0; s < tu->num_strings; s++) {
      char name[6];
      tuning_note_name(tu->midi[s], name);
      const char c = tu->spelling[s];
      const char upper = (char)(c >= 'a' ? c - 32 : c);
      CHECK(name[0] == upper, "%s string %d: %s vs %c", tu->name, s, name, c);
    }
  }

  // Nearest string and its offset.
  float cents = 0.0f;
  int s = tuning_nearest_string(g, tuning_midi_to_hz(55, 440.0f) * 1.01f, 440.0f, &cents);
  CHECK(s == 2, "G3 string, got %d", s);
  CHECK_NEAR(cents, 17.226, 0.01, "+1%% is 17.2 cents, got %f", cents);
  s = tuning_nearest_string(g, 392.0f, 440.0f, &cents);
  CHECK(s == 0, "5th string g4, got %d", s);
  s = tuning_nearest_string(g, 146.0f, 440.0f, &cents);
  CHECK(s == 1 && cents < 0, "D3 flat, got %d %f", s, cents);
  CHECK(tuning_nearest_string(g, 0.0f, 440.0f, &cents) == -1, "no pitch");

  char buf[6];
  tuning_note_name(61, buf);
  CHECK(strcmp(buf, "C#4") == 0, "C#4, got %s", buf);
  tuning_note_name(48, buf);
  CHECK(strcmp(buf, "C3") == 0, "C3, got %s", buf);
}
