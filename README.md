# Agordilo Banjo Tuner

A microphone tuner for 5-string banjo on Pebble watches, made first for the
round Pebble Round 2. *Agordilo* is Esperanto for "tuner".

**Status:** first prototype. It listens, finds the nearest string of the
chosen tuning, and shows its offset in cents and the measured frequency.
It also says by vibration which way to turn the peg. More tunings, a by-ear
mode and an adjustable A4 reference are planned.

## Tunings

Open G (gDGBD), sawmill (gDGCD) and double C (gCGCD). **Down** opens them, one
card for each, showing how many semitones each string has to go up or down from
the tuning in use. **Up** and **Down**, or a swipe on the watches with a touchscreen, turn the cards;
**Select** takes the one shown and **Back** changes nothing. The watch remembers
the choice.

While the cards are open you can also strum all open strings once and let them
ring. The watch turns to the tuning it hears and starts tuning to it two seconds
later; **Back** undoes that. Turn the cards after the strum to see the way from there
to another tuning. **Up** and **Down** still turn them just after they have closed. If it is not sure, it says so and changes nothing. It
only knows the tunings on the cards, and the strings should be within about 30
cents of one of them. You can also say which tuning the banjo is in by choosing it
with **Select** and pressing **Down** again.

Choosing a new tuning starts a retune. On the Round 2, the tuner is a drawing of the
banjo's neck: strings still to move are orange, strings in tune green, and the one
being heard has a coloured tag. Pluck them in any order. When all have arrived,
"Check all five" asks for one round of all strings, because turning one peg shifts
the others a little. If the app is closed half way, it goes on from there next time.
The other watches show the same steps as text.

The screen stays lit while the watch hears strings, and for ten seconds after.

## Tuning by feel

| Vibration | Meaning |
|---|---|
| four short | tune higher |
| long, short, long, short | tune lower |
| one steady second | in tune (within 5 cents) |

As with a parking sensor, the pulses come closer together once the string is within
50 cents.

The direction is repeated while the string rings; "in tune" comes once per
pluck. Far off, about halfway between two strings, the watch stays still, because it
cannot be sure which one is meant: look at the screen. **Up** turns the vibrations off and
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
  detector (`halfband.h`), the way from one tuning to another and which string is
  meant on it (`retune.c`), the rules for the vibrations (`hint.c`), and the tuning
  tables and cents arithmetic (`tuning.c`).
- `src/c/main.c`: the watch app; `src/c/neck.c`: the drawing of the neck.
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
| `emery` | Pebble Time 2 | checked in the emulator only |
| `flint` | Pebble 2 Duo | checked in the emulator only; readings cut off the top line |
