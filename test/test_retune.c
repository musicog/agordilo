#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "hint.h"
#include "retune.h"

extern int g_verbose;

// The tunings in the app, and others it may get one day.
static const Tuning tunings[] = {
  { "Open G", "gDGBD", 5, { 67, 50, 55, 59, 62 } },   { "Sawmill", "gDGCD", 5, { 67, 50, 55, 60, 62 } },
  { "Double C", "gCGCD", 5, { 67, 48, 55, 60, 62 } }, { "Open C", "gCGCE", 5, { 67, 48, 55, 60, 64 } },
  { "Drop C", "gCGBD", 5, { 67, 48, 55, 59, 62 } },   { "G minor", "gDGAD", 5, { 67, 50, 55, 58, 62 } },
  { "Open D", "fDFAD", 5, { 66, 50, 54, 57, 62 } },   { "D minor", "fDFAD", 5, { 65, 50, 53, 57, 62 } },
};
#define NUM ((int)(sizeof(tunings) / sizeof(tunings[0])))

static float at(int midi, double cents) {
  return (float)(440.0 * pow(2.0, (midi - 69) / 12.0 + cents / 1200.0));
}

// Every string of every change is known, and gets the right direction, from a little
// behind its old place all the way to its target.
static void test_way(void) {
  int moves = 0, misled = 0;
  for (int a = 0; a < NUM; a++) {
    for (int b = 0; b < NUM; b++) {
      if (a == b) continue;
      Retune r;
      retune_init(&r, &tunings[a]);
      retune_begin(&r, &tunings[b]);
      for (int s = 0; s < 5; s++) {
        const int from = -100 * retune_steps(&r, s);
        const int side = from < 0 ? -1 : 1;
        // The usual rule, for comparison: wrong at the old place for some strings.
        float cents;
        bool sure;
        if (from != 0) {
          moves++;
          misled += tuning_nearest_string(&tunings[b], at(tunings[a].midi[s], 0), 440.0f, &cents) != s;
        }
        for (int off = side * from + 45; off >= -45; off--) {
          const int i = retune_string(&r, at(tunings[b].midi[s], side * off), 440.0f, &cents, &sure);
          CHECK(i == s && fabs(cents - side * off) < 0.1, "%s to %s, string %d, %d cents to go: taken for %d, %.1f cents",
                tunings[a].name, tunings[b].name, s, off, i, cents);
          CHECK(sure, "%s to %s, string %d, %d cents to go: silent",
                tunings[a].name, tunings[b].name, s, off);
        }
      }
    }
  }
  CHECK(misled > 0, "the nearest target would have done as well");
  if (g_verbose) printf("  retuning: %d strings to move, the nearest target is the wrong one for %d\n", moves, misled);
}

// Without a retune, or once a string has arrived, the nearest target counts.
static void test_nearest(void) {
  for (int a = 0; a < NUM; a++) {
    Retune r;
    retune_init(&r, &tunings[a]);
    for (double hz = 60.0; hz < 600.0; hz *= 1.003) {
      float c1, c2;
      const int i = retune_string(&r, (float)hz, 440.0f, &c1, NULL), j = tuning_nearest_string(&tunings[a], (float)hz, 440.0f, &c2);
      CHECK(i == j && fabs(c1 - c2) < 0.01, "%s, %.1f Hz: %d or %d", tunings[a].name, hz, i, j);
    }
  }
  Retune r;
  retune_init(&r, &tunings[0]);
  CHECK(retune_string(&r, 0.0f, 440.0f, NULL, NULL) == -1, "no pitch");
}

// How far off a string still gets a direction, in cents, going up or down in steps of one.
static int reach(const Retune *r, int s, int way) {
  for (int off = 0; off < 700; off++) {
    float cents;
    bool sure;
    const int i = retune_string(r, at(r->to->midi[s], way * off), 440.0f, &cents, &sure);
    if (i != s || !sure) return off;
  }
  return 700;
}

// On the watch, a G3 more than 80 cents off got no direction, though no other string is
// near it. There must be one until it could as well be the next string.
static void test_reach(void) {
  static const int up[5] = { 700, 230, 180, 130, 230 }, down[5] = { 230, 700, 230, 180, 130 };
  Retune r;
  retune_init(&r, &tunings[0]);
  for (int s = 0; s < 5; s++) {
    const int u = reach(&r, s, 1), d = reach(&r, s, -1);
    CHECK(abs(u - up[s]) <= 1 && abs(d - down[s]) <= 1, "open G, string %d: from -%d to +%d", s, d, u);
  }
  // Two strings a whole tone apart still leave the usual 80 cents.
  retune_init(&r, &tunings[1]);
  CHECK(abs(reach(&r, 3, 1) - 81) <= 1 && abs(reach(&r, 4, -1) - 81) <= 1, "C4 up %d, D4 down %d", reach(&r, 3, 1), reach(&r, 4, -1));
}

// Broken off half way, by a notification say, and taken up again.
static void test_resume(void) {
  Retune r;
  retune_init(&r, &tunings[0]);
  retune_begin(&r, &tunings[2]);
  retune_reading(&r, 1, 0);
  uint8_t place[5];
  memcpy(place, r.place, 5);
  retune_resume(&r, &tunings[2], place);
  CHECK(r.active && r.heard && retune_steps(&r, 1) == 0 && retune_steps(&r, 3) == 1, "goes on");
  retune_resume(&r, &tunings[2], tunings[2].midi);
  CHECK(!r.active && retune_arrived(&r), "nothing left to go on with");
}

static int num_tuned(const Retune *r) {
  int n = 0;
  for (int i = 0; i < 5; i++) n += r->tuned[i];
  return n;
}

// Open G to double C: the 4th string down two, the 2nd up one, then the check.
static void test_progress(void) {
  Retune r;
  retune_init(&r, &tunings[0]);
  CHECK(!r.active && retune_arrived(&r), "nothing to do");
  CHECK(retune_reading(&r, 1, 0) && r.tuned[1] && !r.active, "strings in tune are noted in normal use too");
  retune_begin(&r, &tunings[2]);
  CHECK(r.active && !r.heard && !retune_arrived(&r) && num_tuned(&r) == 0, "on the way");
  CHECK(retune_steps(&r, 1) == -2 && retune_steps(&r, 3) == 1 && retune_steps(&r, 0) == 0, "steps %d and %d",
        retune_steps(&r, 1), retune_steps(&r, 3));
  CHECK(!retune_reading(&r, 1, 150) && r.heard && retune_steps(&r, 1) == -2, "still on the way");
  CHECK(!retune_reading(&r, 1, HINT_IN_TUNE_CENTS + 0.1f), "nearly");
  CHECK(retune_reading(&r, 1, HINT_IN_TUNE_CENTS - 0.1f), "the 4th arrives");
  CHECK(retune_steps(&r, 1) == 0 && r.tuned[1] && !retune_arrived(&r), "one to go");
  CHECK(!retune_reading(&r, 1, HINT_LEAVE_CENTS - 0.1f) && r.tuned[1], "wavers");
  CHECK(retune_reading(&r, 1, -HINT_LEAVE_CENTS - 0.1f) && !r.tuned[1], "out of tune again");
  CHECK(retune_steps(&r, 1) == 0, "but it has arrived");
  retune_reading(&r, 1, 0);

  // A change of mind on the way starts from where the strings are now.
  Retune other = r;
  retune_begin(&other, &tunings[0]);
  CHECK(other.heard, "the places are still known");
  CHECK(retune_steps(&other, 1) == 2 && retune_steps(&other, 3) == 0, "back again: %d and %d",
        retune_steps(&other, 1), retune_steps(&other, 3));

  CHECK(retune_reading(&r, 3, 0) && retune_arrived(&r), "the 2nd arrives");
  CHECK(num_tuned(&r) == 1 && r.tuned[3] && !retune_checked(&r), "the others are to be checked");
  static const int rest[] = { 0, 1, 2, 4 };
  for (int i = 0; i < 4; i++) {
    CHECK(!retune_checked(&r), "%d checked too soon", i);
    CHECK(retune_reading(&r, rest[i], 1), "string %d checked", rest[i]);
  }
  CHECK(retune_checked(&r), "done");
}

static void test_letters(void) {
  char buf[4];
  tuning_letter(&tunings[0], 0, 66, buf);
  CHECK(strcmp(buf, "f#") == 0, "5th string at F#4: %s", buf);
  tuning_letter(&tunings[0], 1, 48, buf);
  CHECK(strcmp(buf, "C") == 0, "4th string at C3: %s", buf);
  for (int i = 0; i < g_num_tunings; i++) {
    CHECK(tuning_find(g_tunings[i].midi, 5) == i, "%s not found", g_tunings[i].name);
    for (int s = 0; s < 5; s++) {
      tuning_letter(&g_tunings[i], s, g_tunings[i].midi[s], buf);
      CHECK(buf[0] == g_tunings[i].spelling[s], "%s, string %d: %s", g_tunings[i].name, s, buf);
    }
  }
  static const uint8_t none[5] = { 67, 48, 55, 59, 62 };
  CHECK(tuning_find(none, 5) == -1, "a tuning not in the table");
}

void test_retune(void) {
  test_way();
  test_nearest();
  test_reach();
  test_resume();
  test_progress();
  test_letters();
}
