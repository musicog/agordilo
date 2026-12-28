# Host tests for the portable core. Run from the repository root with
#   make -C test        (or: make -C test verbose)
CC ?= cc
CORE := ../src/c/core
# The core must build warning-free as plain C99, with no Pebble headers and
# no silent float -> double promotion (expensive on the watch's single-precision FPU).
CORE_CFLAGS := -std=c99 -O2 -Wall -Wextra -Werror -pedantic -Wdouble-promotion -Wconversion -I$(CORE)
TEST_CFLAGS := -std=c99 -O2 -Wall -Wextra -D_DEFAULT_SOURCE -I$(CORE)
BUILD := build

CORE_SRC := $(wildcard $(CORE)/*.c)
CORE_OBJ := $(patsubst $(CORE)/%.c,$(BUILD)/core_%.o,$(CORE_SRC))
TEST_SRC := main.c synth.c test_tuning.c test_pitch.c test_steady.c test_hint.c test_retune.c test_strum.c
TEST_OBJ := $(patsubst %.c,$(BUILD)/%.o,$(TEST_SRC))

.PHONY: test verbose clean
test: $(BUILD)/run_tests
	./$(BUILD)/run_tests

verbose: $(BUILD)/run_tests
	./$(BUILD)/run_tests -v

$(BUILD)/run_tests: $(CORE_OBJ) $(TEST_OBJ)
	$(CC) -o $@ $^ -lm

$(BUILD)/core_%.o: $(CORE)/%.c $(wildcard $(CORE)/*.h) | $(BUILD)
	$(CC) $(CORE_CFLAGS) -c -o $@ $<

$(BUILD)/%.o: %.c $(wildcard *.h) $(wildcard $(CORE)/*.h) | $(BUILD)
	$(CC) $(TEST_CFLAGS) -c -o $@ $<

$(BUILD):
	mkdir -p $@

clean:
	rm -rf $(BUILD)
