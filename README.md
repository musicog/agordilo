# Agordilo Banjo Tuner

A microphone tuner for 5-string banjo on Pebble watches, made first for the
round Pebble Round 2. *Agordilo* is Esperanto for "tuner".

**Status:** first prototype. It listens, finds the nearest string of the
chosen tuning, and shows its offset in cents and the measured frequency.
It also says by vibration which way to turn the peg. More tunings, a by-ear
mode and an adjustable A4 reference are planned.

## Tunings

Open G (gDGBD), sawmill (gDGCD) and double C (gCGCD). **Down** opens them, one
card for each, showing which strings to retune from the tuning in use. **Up**
and **Down**, or a swipe on the watches with a touchscreen, turn the cards;
**Select** takes the one shown and **Back** changes nothing. The watch remembers
the choice.

While the cards are open you can also strum all open strings once and let them
ring. The watch turns to the tuning it hears and starts tuning to it two seconds
later; **Back** undoes that. If it is not sure, it says so and changes nothing. It
only knows the tunings on the cards, and the strings should be within about 30
cents of one of them.

## Tuning by feel

| Vibration | Meaning |
|---|---|
| two short | tune higher |
| one long | tune lower |
| three short | tune higher, more than 50 cents |
| two long | tune lower, more than 50 cents |
| a fast run of eleven | in tune (within 5 cents) |

The direction is repeated while the string rings; "in tune" comes once per
pluck. More than 80 cents off, the watch stays still, because it cannot be sure
which string is meant: look at the screen. Only a string that is tuned
differently in another tuning gets a direction from farther away, so that you
can also change tunings by feel. **Up** turns the vibrations off and
on, and the watch remembers the setting. Notifications vibrate too; the watch's
Quiet Time holds them back but lets the tuner's own vibrations through, so the
start screen suggests it while it is off.

## Development

**Licence.** Agordilo is released under the MIT licence; see [LICENSE](LICENSE).

**Acknowledgement.** This application is developed using Anthropic's
[Claude Code](https://claude.com/claude-code), an agentic coding harness for
large language models.

**Dependencies.**

| What | Used for | Licence |
|---|---|---|
| [pebble-tool](https://github.com/coredevices/pebble-tool) 5.3 | build, install, emulator | MIT |
| Pebble SDK 4.44 (from [PebbleOS](https://github.com/coredevices/PebbleOS)) | headers, and `libpebble.a`, which is linked into the app | Apache-2.0 |
| GNU Arm toolchain (GCC 14.2), shipped with the SDK | compiler | GPL-3.0; the soft-float routines it links into the app are covered by the GCC Runtime Library Exception |
| A C99 compiler and `make` | host tests | n/a |

**Third-party code.** None. The pitch detector implements YIN from the paper
(A. de Cheveigné and H. Kawahara, "YIN, a fundamental frequency estimator for
speech and music", *JASA* 111(4), 2002); the code is original. So is the strum
recogniser, a peak-matching method worked out on recordings from the watch.

## Layout

- `src/c/core/`: portable C99, no Pebble headers: the pitch detector
  (`pitch.c`), the check that only lets steady pitches through (`steady.c`),
  the strum recogniser (`strum.c`), the low-pass filter it shares with the pitch
  detector (`halfband.h`), the rules for the vibrations (`hint.c`), and the tuning
  tables and cents arithmetic (`tuning.c`).
- `src/c/main.c`: the watch app.
- `test/`: host tests for the core, on synthetic plucked strings.

## Building

Install the Pebble SDK with `pebble-tool`, then:

```bash
pebble build                        # builds for gabbro, emery and flint
pebble install --emulator gabbro    # runs in the Round 2 emulator
pebble emu-mic --tone 196           # feeds the emulator's microphone a G3
make -C test                        # host tests for src/c/core
```

To install on a watch, enable the developer connection in the Pebble phone
app and run `pebble install --phone <phone IP>`.

## Platforms

| Platform | Watch | Status |
|---|---|---|
| `gabbro` | Pebble Round 2 | primary; checked in the emulator |
| `emery` | Pebble Time 2 | builds; not yet checked |
| `flint` | Pebble 2 Duo | builds; not yet checked |
