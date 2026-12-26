#include <stdio.h>
#include <string.h>

#include "check.h"

int g_checks, g_failures, g_verbose;

void test_tuning(void);
void test_pitch(void);
void test_steady(void);
void test_hint(void);

int main(int argc, char **argv) {
  for (int i = 1; i < argc; i++) {
    if (strcmp(argv[i], "-v") == 0) g_verbose = 1;
  }
  test_tuning();
  test_pitch();
  test_steady();
  test_hint();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
