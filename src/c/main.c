// Agordilo Banjo Tuner: first prototype screen.
//
// Listens on the watch microphone, shows the nearest string of the tuning,
// its offset in cents and the measured frequency, and says by vibration which
// way to turn the peg. Down opens the tunings, one card for each; there, a strum of
// all open strings chooses too. Choosing another tuning starts a retune: all changes
// stay on screen until every string has been checked. The pitch detector, the strum
// recogniser, the way from tuning to tuning, the rules for the vibrations and the
// tuning tables live in src/c/core (portable C, tested on the host).
#include <pebble.h>

#include "core/hint.h"
#include "core/pitch.h"
#include "core/retune.h"
#include "core/steady.h"
#include "core/strum.h"
#include "core/tuning.h"
#include "neck.h"

#define FRAME_MS 20         // one detector analysis per microphone frame
#define DIM_FRAMES 100      // dim the reading 2 s after the last valid one: no longer live
#define HOLD_FRAMES 500     // ... and keep showing it until 10 s after
#define IDLE_FRAMES 4500    // stop listening after 90 s without a reading (battery)
#define REDRAW_FRAMES 5     // refresh a running reading at most every 100 ms
#define IN_TUNE_CENTS 3
#define FOCUS_REST_MS 1000  // no buzz this soon after a notification: its own would confuse
#define NOTICE_MS 1500      // how long "buzz on" or "buzz off" stays after pressing Up
#define HEARD_MS 2000       // how long a recognised strum can be undone before the tuner takes over
#define LATE_MS 2000        // after that, Up and Down still turn the cards for this long

// Storage keys.
#define PERSIST_BUZZ 1    // bool; absent means on
#define PERSIST_TUNING 2  // the notes of the strings, as in Tuning.midi; absent means the first tuning
#define PERSIST_PLACE 3   // the note each string is at, while on the way to that tuning; absent if all are there

typedef enum {
  ST_LISTENING,  // microphone on, no current reading
  ST_READING,    // microphone on, showing a reading
  ST_PAUSED,     // microphone off after the idle timeout or an interruption
  ST_MIC_OFF,    // permission denied
  ST_MIC_ERROR,  // busy, unavailable, ...
} State;

static Window *s_window;
static Layer *s_canvas;
static Window *s_cards_window;
static Layer *s_cards;

static PitchDetector s_det;
static SteadyPitch s_steady;
static HintState s_hint;
static bool s_buzz = true;    // the user wants vibrations
static AppTimer *s_notice;    // running while the notice is on screen
static State s_state;
static MicCaptureStartResult s_error;
static bool s_resume_on_focus;
static int s_tuning;  // set it with set_tuning
static Retune s_retune;  // where the strings are, on the way to it
static int s_card;    // the tuning on the card shown
static bool s_choosing;  // the cards are open, and the microphone is for strums

typedef enum {
  CARD_CHOOSING,
  CARD_HEARD,   // a strum was recognised, and the card shown is its tuning
  CARD_UNSURE,  // a strum was not recognised
} CardState;

static CardState s_card_state;
static AppTimer *s_heard;       // running while in CARD_HEARD
static StrumListener *s_strum;  // while the cards are open; NULL if there is no memory for it
static float s_a4 = TUNING_DEFAULT_A4_HZ;

static int s_since_valid;  // analyses since the last reading
static int s_idle;         // the same, for the timeout
static int s_since_draw;

// The reading on screen.
static int s_string;  // index into the tuning, 5th string first
static int s_cents;   // rounded, positive = sharp
static int s_hz10;    // tenths of a hertz
static bool s_dimmed; // held from a while ago, not live

#define COLOR_DIM PBL_IF_COLOR_ELSE(GColorLightGray, GColorWhite)
#define COLOR_OFF PBL_IF_COLOR_ELSE(GColorChromeYellow, GColorWhite)
#define COLOR_ON PBL_IF_COLOR_ELSE(GColorGreen, GColorWhite)

// Keeps the screen lit while strings are heard, and up to HOLD_FRAMES after: both hands
// are on the banjo. Otherwise the system decides, as always (battery).
static void light(bool on) {
  static bool lit;
  if (on == lit) return;
  lit = on;
  light_enable(on);
}

static void set_state(State st) {
  s_state = st;
  if (retune_checked(&s_retune)) s_retune.active = false;
  light(st == ST_READING);
  layer_mark_dirty(s_canvas);
  if (s_cards) layer_mark_dirty(s_cards);
}

// --- microphone -------------------------------------------------------------

static void stop_listening(State next) {
  mic_capture_stop();
  set_state(next);
}

// --- vibration ----------------------------------------------------------------

// Quiet Time is not checked: whoever opens the tuner wants its buzzes, and may
// have turned Quiet Time on to keep those of notifications away.
static void buzz(Hint hint) {
  const HintPattern *p = &g_hint_patterns[hint];
  vibes_enqueue_custom_pattern((VibePattern){ .durations = p->segments, .num_segments = p->num_segments });
}

static void stop_buzz(void) {
  if (s_hint.deaf == 0) return;  // not ours, if anything is buzzing
  vibes_cancel();
  hint_cancel(&s_hint);
}

// Where the strings are is kept only while on the way: a notification or a slip of the
// thumb may close the app before all have arrived.
static void save_places(void) {
  if (retune_arrived(&s_retune)) persist_delete(PERSIST_PLACE);
  else persist_write_data(PERSIST_PLACE, s_retune.place, s_retune.to->num_strings);
}

// For finding out why the watch stayed still: a line for each pluck that got no buzz.
#define PLUCK_FRAMES 100  // judge it after 2 s, or at the next pluck

static struct {
  int frames;    // left until it is judged, 0 for none
  int valid;     // estimates with a pitch
  int readings;  // steady ones among them
  int buzzes;
  int string, cents;  // the last reading
  bool sure;
} s_pluck;

static void judge_pluck(void) {
  if (s_pluck.frames > 0 && s_buzz && s_pluck.buzzes == 0) {
    if (s_pluck.readings == 0) {
      APP_LOG(APP_LOG_LEVEL_INFO, "still: no steady pitch, %d estimates", s_pluck.valid);
    } else {
      APP_LOG(APP_LOG_LEVEL_INFO, "still: %s, %d readings, string %d, %d cents",
              s_pluck.sure ? "too short or resting" : "not sure which string", s_pluck.readings, s_pluck.string,
              s_pluck.cents);
    }
  }
  memset(&s_pluck, 0, sizeof(s_pluck));
}

static void on_reading(float hz) {
  float cents = 0.0f;
  bool sure = false;
  const int idx = retune_string(&s_retune, hz, s_a4, &cents, &sure);
  if (idx < 0) return;
  const int c = (int)(cents + (cents >= 0.0f ? 0.5f : -0.5f));
  const int hz10 = (int)(hz * 10.0f + 0.5f);
  s_since_valid = 0;
  s_idle = 0;
  const bool changed = s_state != ST_READING || s_dimmed || idx != s_string;
  s_dimmed = false;
  s_string = idx;
  s_cents = c;
  s_hz10 = hz10;
  const Hint hint = s_buzz ? hint_next(&s_hint, idx, cents, sure) : HINT_NONE;
  if (hint != HINT_NONE) {
    buzz(hint);
    static const char *const names[HINT_KINDS] = { "-", "higher", "lower", "far, higher", "far, lower", "in tune" };
    APP_LOG(APP_LOG_LEVEL_INFO, "buzz: %s, string %d, %d cents, %d.%d Hz", names[hint], idx, c,
            hz10 / 10, hz10 % 10);
  }
  s_pluck.readings++;
  s_pluck.buzzes += hint != HINT_NONE;
  s_pluck.string = idx;
  s_pluck.cents = c;
  s_pluck.sure = sure;
  const bool first = !s_retune.heard;
  const bool progress = retune_reading(&s_retune, idx, cents);
  if (progress || first) save_places();
  if (progress) {
    APP_LOG(APP_LOG_LEVEL_INFO, "retune: string %d %s, %d cents%s", idx, s_retune.tuned[idx] ? "in tune" : "off again", c,
            retune_checked(&s_retune) ? ", all checked" : retune_arrived(&s_retune) ? ", check" : "");
  }
  // Nothing new is heard during a buzz: show the reading it stands for.
  if (changed || progress || hint != HINT_NONE || s_since_draw >= REDRAW_FRAMES) {
    s_since_draw = 0;
    set_state(ST_READING);
  }
}

// --- timing probe (prototype) -------------------------------------------------
// Logs every 5 s how long the detector takes per microphone frame, and how many
// samples arrived against the wall clock (16 per ms; fewer means dropped frames).
// Read it with `pebble logs`. The apps are built without hardware floating point.

#define PROBE_PERIOD_MS 5000

static int64_t s_probe_start;
static int s_probe_frames, s_probe_samples, s_probe_busy, s_probe_max;

static int64_t now_ms(void) {
  time_t s;
  uint16_t ms;
  time_ms(&s, &ms);
  return (int64_t)s * 1000 + ms;
}

static void probe_reset(int64_t now) {
  s_probe_start = now;
  s_probe_frames = s_probe_samples = s_probe_busy = s_probe_max = 0;
}

static void probe_add(int64_t t0, int64_t t1, size_t samples) {
  const int busy = (int)(t1 - t0);
  s_probe_frames++;
  s_probe_samples += (int)samples;
  s_probe_busy += busy;
  if (busy > s_probe_max) s_probe_max = busy;
  const int wall = (int)(t1 - s_probe_start);
  if (wall < PROBE_PERIOD_MS) return;
  const int avg100 = s_probe_busy * 100 / s_probe_frames;
  APP_LOG(APP_LOG_LEVEL_INFO, "dsp: %d frames, %d of %d samples, busy %d.%02d ms avg, %d max, %d%% load",
          s_probe_frames, s_probe_samples, wall * 16, avg100 / 100, avg100 % 100, s_probe_max,
          s_probe_busy * 100 / wall);
  probe_reset(t1);
}

// The detector's estimates, ten analyses (200 ms) to a line:
//   est <number of the first analysis> <10 x 6 characters>
// A gap in the numbers means lost lines; they restart at 0 with the microphone.
// Each analysis is two 18-bit groups of three base64 digits, high digit first:
//   raw_hz in 1/64 Hz (16 bits), valid, onset
//   level in -1/4 dB of full scale (9 bits), confidence in 1/511 (9 bits)
#define PROBE_ESTIMATES 0  // 1 to log them: about five lines a second over Bluetooth
#define EST_PER_LINE 10

static char s_est_line[EST_PER_LINE * 6 + 1];
static int s_est_seq;    // analyses since the microphone started
static int s_est_first;  // number of the first analysis on this line
static int s_est_count;  // analyses on this line

static void est_reset(void) {
  s_est_seq = s_est_first = s_est_count = 0;
}

static void est_put18(char *p, uint32_t v) {
  static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  p[0] = digits[(v >> 12) & 63];
  p[1] = digits[(v >> 6) & 63];
  p[2] = digits[v & 63];
}

static void est_add(const PitchResult *r, int analyses) {
  if (s_est_count == 0) s_est_first = s_est_seq;
  s_est_seq += analyses;
  const uint32_t hz64 = (uint32_t)(r->raw_hz * 64.0f + 0.5f);
  const float db = r->level > 0.0f ? 6.0206f * tuning_log2(r->level) : -127.75f;
  const uint32_t level = db <= -127.75f ? 511 : db >= 0.0f ? 0 : (uint32_t)(-4.0f * db + 0.5f);
  const uint32_t conf = (uint32_t)(r->confidence * 511.0f + 0.5f);
  char *p = s_est_line + 6 * s_est_count;
  est_put18(p, hz64 << 2 | (uint32_t)r->valid << 1 | (uint32_t)r->onset);
  est_put18(p + 3, level << 9 | conf);
  if (++s_est_count == EST_PER_LINE) {
    APP_LOG(APP_LOG_LEVEL_INFO, "est %d %s", s_est_first, s_est_line);
    s_est_count = 0;
  }
}

// Time passes without a reading: dim it, take it away, and at last stop listening.
static void no_reading(int frames) {
  s_since_valid += frames;
  s_idle += frames;
  if (s_state == ST_READING) {
    if (s_since_valid >= HOLD_FRAMES) {
      set_state(ST_LISTENING);
    } else if (s_since_valid >= DIM_FRAMES && !s_dimmed) {
      s_dimmed = true;
      set_state(ST_READING);
    }
  }
  if (s_idle >= IDLE_FRAMES) {
    stop_listening(ST_PAUSED);
  }
}

// Returns the number of analyses run; *out then holds the latest result.
static int handle_frame(const int16_t *samples, size_t sample_count, PitchResult *out) {
  switch (hint_listen(&s_hint)) {
    case HINT_IGNORE:
      s_since_draw++;
      no_reading(1);
      return 0;
    case HINT_RESUME:
      pitch_resume(&s_det);
      steady_resume(&s_steady);
      break;
    case HINT_HEAR:
      break;
  }
  PitchResult r;
  const int analyses = pitch_process(&s_det, samples, sample_count, &r);
  if (analyses == 0) return 0;
  *out = r;
  s_since_draw += analyses;
  if (r.onset) {
    if (s_pluck.frames <= PLUCK_FRAMES - 5) judge_pluck();  // else still the same attack
    s_pluck.frames = PLUCK_FRAMES;
    hint_pluck(&s_hint);
  } else if (s_pluck.frames > 0 && --s_pluck.frames == 0) {
    s_pluck.frames = 1;
    judge_pluck();
  }
  s_pluck.valid += r.valid;
  float hz;
  if (steady_add(&s_steady, &r, &hz)) {
    on_reading(hz);
  } else {
    no_reading(analyses);
  }
  return analyses;
}

static void hear_strum(const int16_t *samples, size_t sample_count);

static void mic_data(const int16_t *samples, size_t sample_count, void *context) {
  if (s_choosing) {
    hear_strum(samples, sample_count);
    return;
  }
  const int64_t t0 = now_ms();
  PitchResult r;
  const int analyses = handle_frame(samples, sample_count, &r);
  probe_add(t0, now_ms(), sample_count);  // the estimate log is not the detector's cost
  if (PROBE_ESTIMATES && analyses > 0) est_add(&r, analyses);
}

static void mic_stopped(MicCaptureStopReason reason, void *context) {
  stop_buzz();
  if (reason == MicCaptureStopReasonPermissionRevoked) {
    s_error = MicCaptureStartErrPermissionDenied;
    set_state(ST_MIC_OFF);
  } else {
    s_resume_on_focus = true;  // e.g. a notification took the screen
    set_state(ST_PAUSED);
  }
}

// Start afresh, for the tuner or for strums, whichever is on screen.
static void forget_sound(void) {
  PitchConfig cfg;
  pitch_default_config(&cfg);
  pitch_init(&s_det, &cfg);
  steady_init(&s_steady);
  hint_init(&s_hint);
  if (s_strum) strum_init(s_strum, g_tunings, g_num_tunings, s_a4);
  s_since_valid = s_idle = s_since_draw = 0;
  probe_reset(now_ms());
  est_reset();
}

static void start_listening(void) {
  forget_sound();
  s_resume_on_focus = false;
  const MicCaptureHandlers handlers = { .data = mic_data, .stopped = mic_stopped };
  s_error = mic_capture_start(handlers, NULL);
  if (s_error == MicCaptureStartOk) {
    set_state(ST_LISTENING);
  } else {
    set_state(s_error == MicCaptureStartErrPermissionDenied ? ST_MIC_OFF : ST_MIC_ERROR);
  }
}

// The tuner and the cards take turns with the microphone. It stays on between them:
// started again right after a stop, it may still be busy.
static void listen_afresh(void) {
  if (s_state == ST_LISTENING || s_state == ST_READING) {
    forget_sound();
    set_state(ST_LISTENING);
  } else {
    start_listening();
  }
}

static void did_focus(bool in_focus) {
  layer_mark_dirty(s_canvas);  // Quiet Time may have changed meanwhile
  if (in_focus && s_resume_on_focus && s_state == ST_PAUSED) {
    start_listening();
    hint_rest(&s_hint, FOCUS_REST_MS);
  }
}

// --- tuning -----------------------------------------------------------------

// The note each string is at now, as far as is known. A tuning chosen by hand and left
// again before any string was heard counts as the one the banjo is in: that is how to
// say so without a strum.
static const uint8_t *places(void) {
  return s_retune.active && s_retune.heard ? s_retune.place : g_tunings[s_tuning].midi;
}

// Changes the tuning, whoever asks for it, also while listening: the reading on
// screen and what the vibrations said were about the old one. If the banjo is not in
// it yet, a retune begins from where the strings are.
static void set_tuning(int index, bool is_in_it) {
  const Tuning *t = &g_tunings[index];
  const bool same = index == s_tuning;
  if (same && !is_in_it) return;
  if (is_in_it) {
    retune_init(&s_retune, t);
  } else {
    if (places() != s_retune.place) retune_init(&s_retune, &g_tunings[s_tuning]);
    retune_begin(&s_retune, t);
  }
  s_tuning = index;
  persist_delete(PERSIST_PLACE);
  if (s_retune.active && s_retune.heard) save_places();
  if (!same) persist_write_data(PERSIST_TUNING, t->midi, t->num_strings);
  APP_LOG(APP_LOG_LEVEL_INFO, "tuning: %s%s", t->spelling, is_in_it ? ", there already" : "");
  stop_buzz();
  hint_forget(&s_hint);
  steady_init(&s_steady);
  if (s_state == ST_READING) set_state(ST_LISTENING);
  layer_mark_dirty(s_canvas);
}

static void load_tuning(void) {
  uint8_t midi[TUNING_MAX_STRINGS];
  const int n = persist_read_data(PERSIST_TUNING, midi, sizeof(midi));
  const int found = n > 0 ? tuning_find(midi, n) : -1;
  if (found >= 0) s_tuning = found;
  const Tuning *t = &g_tunings[s_tuning];
  if (persist_read_data(PERSIST_PLACE, midi, sizeof(midi)) == t->num_strings) retune_resume(&s_retune, t, midi);
  else retune_init(&s_retune, t);
}

// --- drawing ----------------------------------------------------------------

// The top line of every screen: the tuning, or for a moment the answer to Up.
static const char *top_text(const Tuning *t) {
  if (s_notice) return s_buzz ? "buzz on" : "buzz off";
  if (s_state == ST_READING && retune_checked(&s_retune)) return "All in tune";
  if (s_retune.active && retune_arrived(&s_retune)) return "Check all five";
  return s_state == ST_READING && s_dimmed ? PBL_IF_COLOR_ELSE(t->name, "last reading") : t->name;
}

// Draws one centred line (or a wrapped block) of `h` pixels at *y, then moves *y down.
static void text_line(GContext *ctx, const char *text, const char *font_key, GColor color,
                      GRect b, int inset, int *y, int h) {
  graphics_context_set_text_color(ctx, color);
  const GRect r = GRect(b.origin.x + inset, *y, b.size.w - 2 * inset, h);
  graphics_draw_text(ctx, text, fonts_get_system_font(font_key), r,
                     GTextOverflowModeWordWrap, GTextAlignmentCenter, NULL);
  *y += h;
}

static const char *string_ordinal(const Tuning *t, int idx) {
  static const char *const ordinals[] = { "1st", "2nd", "3rd", "4th", "5th" };
  const int number = idx == 0 ? t->num_strings : t->num_strings - idx;
  return ordinals[number - 1];
}

// "in tune", or how far off: `number` cents and `words`, always flat or sharp of the
// target, also on the way to a new tuning. Returns true if in tune.
static bool describe_offset(char *number, size_t len, const char **words) {
  const int mag = s_cents < 0 ? -s_cents : s_cents;
  // On the neck a string turns green when the watch buzzes "in tune": agree with that.
  if (mag <= PBL_IF_ROUND_ELSE(HINT_IN_TUNE_CENTS, IN_TUNE_CENTS)) {
    *words = "in tune";
    return true;
  }
  snprintf(number, len, "%d", mag);
  *words = s_cents < 0 ? "cents flat" : "cents sharp";
  return false;
}

// "4th down 2, 2nd up 1": the way from where the strings are, in semitones.
static void describe_change(const uint8_t *from, const Tuning *to, char *buf, size_t len) {
  size_t n = 0;
  buf[0] = '\0';
  for (int i = 0; i < to->num_strings && n < len; i++) {
    const int steps = to->midi[i] - from[i];
    if (steps == 0) continue;
    n += snprintf(buf + n, len - n, "%s%s %s %d", n ? ", " : "", string_ordinal(to, i), steps > 0 ? "up" : "down",
                  abs(steps));
  }
}

#ifdef PBL_ROUND
// The tuner on a round screen: always the neck, retuning or not.
static void draw_neck(GContext *ctx, const Tuning *t) {
  char number[12], hz[24];
  NeckView v = { .title = top_text(t), .tuning = t, .place = s_retune.place, .tuned = s_retune.tuned,
                 .active = -1, .listening = s_state != ST_PAUSED, .say = "Pluck a\nstring", .say_color = GColorWhite,
                 .foot = !s_buzz ? "buzz off" : quiet_time_is_active() ? "listening" : "use Quiet Time" };
  if (s_state == ST_PAUSED) {
    v.say = "Paused";
    v.foot = "Press Select";
  } else if (s_state == ST_READING) {
    v.active = s_string;
    const bool in_tune = describe_offset(number, sizeof(number), &v.say);
    if (!in_tune) v.number = number;
    v.say_color = s_dimmed ? COLOR_DIM : in_tune ? COLOR_ON : COLOR_OFF;
    snprintf(hz, sizeof(hz), "%d.%d Hz", s_hz10 / 10, s_hz10 % 10);
    if (s_buzz) v.foot = hz;  // that it is off must not go unnoticed
  }
  neck_draw(ctx, &v);
}
#endif

static void draw_reading(GContext *ctx, GRect b, const Tuning *t) {
  char note[8], label[16], cents[28], hz[24];
  tuning_note_name(t->midi[s_string], note);
  // Banjo players write the short 5th string in lower case: gDGBD.
  if (t->spelling[s_string] >= 'a' && note[0] >= 'A' && note[0] <= 'G') note[0] += 'a' - 'A';
  snprintf(label, sizeof(label), "%s string", string_ordinal(t, s_string));
  char number[12] = "";
  const char *words;
  const bool in_tune = describe_offset(number, sizeof(number), &words);
  snprintf(cents, sizeof(cents), "%s%s%s", number, in_tune ? "" : " ", words);
  snprintf(hz, sizeof(hz), "%d.%d Hz", s_hz10 / 10, s_hz10 % 10);

  // A held reading loses its colour; without colour, the top line says so.
  const GColor main_color = s_dimmed ? COLOR_DIM : GColorWhite;
  const GColor cents_color = s_dimmed ? COLOR_DIM : in_tune ? COLOR_ON : COLOR_OFF;

  const int total = 22 + 50 + 24 + 34 + 28;
  int y = b.origin.y + (b.size.h - total) / 2;
  text_line(ctx, top_text(t), FONT_KEY_GOTHIC_18, COLOR_DIM, b, 0, &y, 22);
  y -= 6;  // Bitham sits low in its line box
  text_line(ctx, note, FONT_KEY_BITHAM_42_BOLD, main_color, b, 0, &y, 56);
  text_line(ctx, label, FONT_KEY_GOTHIC_18, main_color, b, 0, &y, 24);
  text_line(ctx, cents, FONT_KEY_GOTHIC_28_BOLD, cents_color, b, 0, &y, 34);
  text_line(ctx, hz, FONT_KEY_GOTHIC_24, COLOR_DIM, b, 0, &y, 28);
}

static void draw_message(GContext *ctx, GRect b, const Tuning *t, const char *headline,
                         const char *detail, const char *footer) {
  const int inset = PBL_IF_ROUND_ELSE(34, 8);
  const int detail_h = detail ? 50 : 0;
  const int total = 22 + 36 + detail_h + (footer ? 24 : 0);
  int y = b.origin.y + (b.size.h - total) / 2;
  text_line(ctx, top_text(t), FONT_KEY_GOTHIC_18, COLOR_DIM, b, 0, &y, 22);
  text_line(ctx, headline, FONT_KEY_GOTHIC_28_BOLD, GColorWhite, b, inset / 2, &y, 36);
  if (detail) text_line(ctx, detail, FONT_KEY_GOTHIC_18, GColorWhite, b, inset, &y, detail_h);
  if (footer) text_line(ctx, footer, FONT_KEY_GOTHIC_18, COLOR_DIM, b, 0, &y, 24);
}

static void canvas_update(Layer *layer, GContext *ctx) {
  graphics_context_set_fill_color(ctx, GColorBlack);
  graphics_fill_rect(ctx, layer_get_bounds(layer), 0, GCornerNone);
  // The microphone indicator obstructs part of the screen while listening.
  const GRect b = layer_get_unobstructed_bounds(layer);
  const Tuning *t = &g_tunings[s_tuning];
  char spelled[72];
  int n = 0;
  for (int i = 0; i < t->num_strings; i++) {
    if (i) spelled[n++] = ' ';
    spelled[n++] = t->spelling[i];
  }
  spelled[n] = '\0';
  // An app can read Quiet Time but not set it. It holds back the buzzes of
  // notifications, which could be taken for ours, and lets ours through.
  if (s_buzz && !quiet_time_is_active()) {
    snprintf(spelled + n, sizeof(spelled) - n, "\nTip: use Quiet Time");
  }

#ifdef PBL_ROUND
  if (s_state == ST_READING || s_state == ST_LISTENING || s_state == ST_PAUSED) {
    draw_neck(ctx, t);
    return;
  }
#endif
  if (!retune_arrived(&s_retune)) describe_change(s_retune.place, t, spelled, sizeof(spelled));

  switch (s_state) {
    case ST_READING:
      draw_reading(ctx, b, t);
      break;
    case ST_LISTENING:
      draw_message(ctx, b, t, "Pluck a string", spelled,
                   s_buzz ? "listening, buzz on" : "listening, buzz off");
      break;
    case ST_PAUSED:
      draw_message(ctx, b, t, "Paused", "Press Select to listen again", NULL);
      break;
    case ST_MIC_OFF:
      draw_message(ctx, b, t, "Microphone off",
                   "Allow it for Agordilo in the phone app, then press Select", NULL);
      break;
    case ST_MIC_ERROR:
      draw_message(ctx, b, t,
                   s_error == MicCaptureStartErrBusy ? "Microphone busy" : "No microphone",
                   "Press Select to try again", NULL);
      break;
  }
}

// --- cards --------------------------------------------------------------------
// One card for each tuning, over the tuner. Up and Down or a swipe turn them, Select
// takes the one shown, Back leaves all as it was. A strum of all open strings turns to
// the tuning it is in, and takes it unless Back comes first. Turning the cards after a
// strum shows the way from the tuning heard to the others.

static void cards_update(Layer *layer, GContext *ctx) {
  graphics_context_set_fill_color(ctx, GColorBlack);
  graphics_fill_rect(ctx, layer_get_bounds(layer), 0, GCornerNone);
  const Tuning *t = &g_tunings[s_card];
  // Whatever the tuning in use, a banjo just heard in this one needs no retuning.
  const uint8_t *place = s_card_state == CARD_HEARD ? t->midi : places();
  const bool there = memcmp(place, t->midi, t->num_strings) == 0;
  const bool in_use = s_card == s_tuning && there;
  const char *foot = s_card == s_tuning ? "Select to keep" : "Select to use";
  if (s_strum && s_state == ST_LISTENING) foot = PBL_IF_ROUND_ELSE("Select, strum", "Select, or strum");
  if (s_card_state == CARD_HEARD) foot = "Back to undo";
  const bool good = s_card_state == CARD_HEARD || (s_card_state == CARD_CHOOSING && there);
  char change[64];

#ifdef PBL_ROUND
  const int from = tuning_find(place, t->num_strings);
  if (from >= 0) snprintf(change, sizeof(change), "semitones\nfrom %s", g_tunings[from].name);
  else snprintf(change, sizeof(change), "semitones\nto go");
  const NeckView v = {
    .title = t->name, .tuning = t, .place = place, .active = -1,
    .listening = s_state == ST_LISTENING,
    .say = s_card_state == CARD_HEARD ? "heard in\nyour strum" : s_card_state == CARD_UNSURE ? "not sure,\nstrum again"
         : in_use ? "in use" : there ? "as it is\nnow" : change,
    .say_color = good ? COLOR_ON : COLOR_OFF, .foot = foot, .dot = s_card, .num_dots = g_num_tunings };
  neck_draw(ctx, &v);
#else
  const GRect b = layer_get_unobstructed_bounds(layer);  // less the microphone indicator
  const bool big = b.size.w >= 200;
  const int name_h = big ? 44 : 34, notes_h = big ? 40 : 32, change_h = big ? 40 : 28, foot_h = big ? 38 : 28;
  int y = b.origin.y + (b.size.h - name_h - notes_h - change_h - foot_h - 8) / 2;

  text_line(ctx, t->name, FONT_KEY_GOTHIC_28_BOLD, GColorWhite, b, 0, &y, name_h);

  const int inset = big ? 10 : 7;
  const int step = (b.size.w - 2 * inset) / t->num_strings;
  for (int i = 0; i < t->num_strings; i++) {
    char note[4];
    tuning_letter(t, i, t->midi[i], note);
    graphics_context_set_text_color(ctx, t->midi[i] == place[i] ? GColorWhite : COLOR_OFF);
    graphics_draw_text(ctx, note, fonts_get_system_font(big ? FONT_KEY_BITHAM_30_BLACK : FONT_KEY_GOTHIC_28_BOLD),
                       GRect(b.origin.x + inset + i * step, y, step, notes_h),
                       GTextOverflowModeWordWrap, GTextAlignmentCenter, NULL);
  }
  y += notes_h;

  describe_change(place, t, change, sizeof(change));
  const char *say = s_card_state == CARD_HEARD ? "heard in your strum" : s_card_state == CARD_UNSURE ? "not sure, strum again"
                  : in_use ? "in use" : there ? "as it is now" : change;
  text_line(ctx, say, big ? FONT_KEY_GOTHIC_24 : FONT_KEY_GOTHIC_18, good ? COLOR_ON : COLOR_OFF, b, 0, &y,
            change_h);
  text_line(ctx, foot, FONT_KEY_GOTHIC_18, COLOR_DIM, b, 0, &y, foot_h);

  const int gap = big ? 16 : 12;
  for (int i = 0; i < g_num_tunings; i++) {
    const GPoint c = GPoint(b.origin.x + b.size.w / 2 + (2 * i - g_num_tunings + 1) * gap / 2, y + 4);
    if (i == s_card) {
      graphics_context_set_fill_color(ctx, GColorWhite);
      graphics_fill_circle(ctx, c, big ? 5 : 4);
    } else {
      graphics_context_set_stroke_color(ctx, COLOR_DIM);
      graphics_draw_circle(ctx, c, big ? 4 : 3);
    }
  }
#endif
}

static void set_card_state(CardState st) {
  if (s_heard) app_timer_cancel(s_heard);
  s_heard = NULL;
  s_card_state = st;
  if (s_cards) layer_mark_dirty(s_cards);
}

static void open_cards(void);

static void turn_card(int by) {
  // After a strum, go on from there: it told which tuning the banjo is in.
  if (s_card_state == CARD_HEARD) set_tuning(s_card, true);
  s_card = (s_card + by + g_num_tunings) % g_num_tunings;
  set_card_state(CARD_CHOOSING);
}

static void take_card(void) {
  set_tuning(s_card, s_card_state == CARD_HEARD);
  window_stack_remove(s_cards_window, true);
}

// The cards have just closed by themselves. A press meant for them must not land on the
// tuner, where Up is the buzz switch: it opens them again, turned by one.
static AppTimer *s_late;

static void late_over(void *context) { s_late = NULL; }

static bool late_turn(int by) {
  if (!s_late) return false;
  app_timer_cancel(s_late);
  s_late = NULL;
  open_cards();
  turn_card(by);
  return true;
}

static void heard_over(void *context) {
  s_heard = NULL;
  take_card();
  s_late = app_timer_register(LATE_MS, late_over, NULL);
}

// The banjo is in this tuning, going by a strum: make it the one to tune to.
static void on_strum(int tuning) {
  s_card = tuning;
  set_card_state(CARD_HEARD);
  s_heard = app_timer_register(HEARD_MS, heard_over, NULL);
}

// For judging a strum again on the computer, with other rules: its peaks, 25 to a line,
//   peaks <25 x 3 characters>
// each an 18-bit group in base64 as above: cents above MIDI note 45 in steps of 1.25
// (12 bits), weight in 1/63 (6 bits). Before them, how clearly each string of the best
// tuning is there, in percent, 5th string first.
#define PROBE_STRUMS 0  // 1 to log them
#define PEAKS_PER_LINE 25

static void log_strum(const StrumListener *s, int tuning) {
  if (tuning < 0) return;
  const float *f = s->fits[tuning].there;
  APP_LOG(APP_LOG_LEVEL_INFO, "strings: %d %d %d %d %d", (int)(100 * f[0]), (int)(100 * f[1]),
          (int)(100 * f[2]), (int)(100 * f[3]), (int)(100 * f[4]));
  char line[3 * PEAKS_PER_LINE + 1];
  int n = 0;
  for (int i = 0; i < s->num_peaks; i++) {
    const uint32_t cents = (uint32_t)((s->peaks[i].cents - 4500.0f) * 0.8f + 0.5f);
    const uint32_t weight = (uint32_t)(s->peaks[i].weight * 63.0f + 0.5f);
    if (weight > 0) est_put18(line + 3 * n++, cents << 6 | weight);
    if (n == PEAKS_PER_LINE || (n > 0 && i == s->num_peaks - 1)) {
      line[3 * n] = '\0';
      APP_LOG(APP_LOG_LEVEL_INFO, "peaks %s", line);
      n = 0;
    }
  }
}

static void hear_strum(const int16_t *samples, size_t sample_count) {
  s_idle++;
  if (s_idle >= IDLE_FRAMES) {
    if (s_card_state == CARD_UNSURE) set_card_state(CARD_CHOOSING);  // no use to strum again now
    stop_listening(ST_PAUSED);
    return;
  }
  if (!s_strum || s_card_state == CARD_HEARD) return;
  StrumResult r;
  bool judged;
  const int64_t t0 = now_ms();
  const StrumVerdict v = strum_process(s_strum, samples, sample_count, &r, &judged);
  if (!judged) return;
  static const char *const names[] = { "nothing", "not sure", "found" };
  APP_LOG(APP_LOG_LEVEL_INFO, "strum: %s, %s, explained %d%%, lead %d%%, weakest %d%%, took %d ms", names[v],
          r.best < 0 ? "-" : g_tunings[r.best].spelling, (int)(100 * r.explained), (int)(100 * r.margin),
          (int)(100 * r.weakest), (int)(now_ms() - t0));
  if (PROBE_STRUMS) log_strum(s_strum, r.best);
  if (v == STRUM_NOTHING) return;
  s_idle = 0;
  if (v == STRUM_FOUND) on_strum(r.best);
  else set_card_state(CARD_UNSURE);
}

static void cards_up(ClickRecognizerRef recognizer, void *context) {
  turn_card(-1);
}

static void cards_down(ClickRecognizerRef recognizer, void *context) {
  turn_card(1);
}

static void cards_select(ClickRecognizerRef recognizer, void *context) {
  take_card();
}

// Undoes a recognised strum, or leaves.
static void cards_back(ClickRecognizerRef recognizer, void *context) {
  if (s_card_state != CARD_HEARD) {
    window_stack_pop(true);
    return;
  }
  s_card = s_tuning;
  set_card_state(CARD_CHOOSING);
  if (s_strum) strum_init(s_strum, g_tunings, g_num_tunings, s_a4);
}

static void cards_click_config(void *context) {
  window_single_click_subscribe(BUTTON_ID_UP, cards_up);
  window_single_click_subscribe(BUTTON_ID_DOWN, cards_down);
  window_single_click_subscribe(BUTTON_ID_SELECT, cards_select);
  window_single_click_subscribe(BUTTON_ID_BACK, cards_back);
}

#ifdef PBL_TOUCH
// A swipe to the left or up brings the next card, to the right or down the previous.
// Read from the raw touches: in the emulator (SDK 4.44) the SDK's swipe recognizer
// reported nothing.
static void cards_touch(const TouchEvent *event, void *context) {
  static GPoint from, to;
  const GPoint p = GPoint(event->x, event->y);
  if (event->type == TouchEvent_Touchdown) from = to = p;
  if (event->type == TouchEvent_PositionUpdate) to = p;
  if (event->type != TouchEvent_Liftoff || event->non_navigational) return;
  const int dx = to.x - from.x, dy = to.y - from.y;
  const int along = abs(dx) > abs(dy) ? dx : dy;
  if (abs(along) >= PBL_DISPLAY_WIDTH / 6) turn_card(along < 0 ? 1 : -1);
}
#endif

static void cards_load(Window *window) {
  Layer *root = window_get_root_layer(window);
  s_cards = layer_create(layer_get_bounds(root));
  layer_set_update_proc(s_cards, cards_update);
  layer_add_child(root, s_cards);
  s_strum = malloc(sizeof(StrumListener));
#ifdef PBL_TOUCH
  window_set_touch_bridge_disabled(window, true);  // or the system may press buttons for swipes
  touch_service_subscribe(cards_touch, NULL);
#endif
}

static void cards_unload(Window *window) {
  set_card_state(CARD_CHOOSING);
  free(s_strum);
  s_strum = NULL;
#ifdef PBL_TOUCH
  touch_service_unsubscribe();
#endif
  layer_destroy(s_cards);
  s_cards = NULL;
}

static void open_cards(void) {
  stop_buzz();
  s_card = s_tuning;
  s_choosing = true;
  window_stack_push(s_cards_window, true);
  listen_afresh();
}

// --- app --------------------------------------------------------------------

static void select_click(ClickRecognizerRef recognizer, void *context) {
  if (s_state == ST_PAUSED || s_state == ST_MIC_OFF || s_state == ST_MIC_ERROR) {
    start_listening();
  }
}

static void notice_over(void *context) {
  s_notice = NULL;
  layer_mark_dirty(s_canvas);
}

static void up_click(ClickRecognizerRef recognizer, void *context) {
  if (late_turn(-1)) return;
  s_buzz = !s_buzz;
  persist_write_bool(PERSIST_BUZZ, s_buzz);
  APP_LOG(APP_LOG_LEVEL_INFO, "buzz switched %s", s_buzz ? "on" : "off");
  if (!s_buzz) stop_buzz();
  if (!s_notice || !app_timer_reschedule(s_notice, NOTICE_MS)) {
    s_notice = app_timer_register(NOTICE_MS, notice_over, NULL);
  }
  layer_mark_dirty(s_canvas);
}

static void down_click(ClickRecognizerRef recognizer, void *context) {
  if (!late_turn(1)) open_cards();
}

static void click_config(void *context) {
  window_single_click_subscribe(BUTTON_ID_UP, up_click);
  window_single_click_subscribe(BUTTON_ID_SELECT, select_click);
  window_single_click_subscribe(BUTTON_ID_DOWN, down_click);
}

static void unobstructed_change(AnimationProgress progress, void *context) {
  layer_mark_dirty(s_canvas);
  if (s_cards) layer_mark_dirty(s_cards);
}

static void window_load(Window *window) {
  Layer *root = window_get_root_layer(window);
  s_canvas = layer_create(layer_get_bounds(root));
  layer_set_update_proc(s_canvas, canvas_update);
  layer_add_child(root, s_canvas);
  unobstructed_area_service_subscribe((UnobstructedAreaHandlers){ .change = unobstructed_change },
                                      NULL);
}

// Back from the cards: listen again.
static void window_appear(Window *window) {
  if (!s_choosing) return;
  s_choosing = false;
  listen_afresh();
}

static void window_unload(Window *window) {
  unobstructed_area_service_unsubscribe();
  layer_destroy(s_canvas);
}

static void init(void) {
  if (persist_exists(PERSIST_BUZZ)) s_buzz = persist_read_bool(PERSIST_BUZZ);
  APP_LOG(APP_LOG_LEVEL_INFO, "start: buzz %s, Quiet Time %s", s_buzz ? "on" : "off", quiet_time_is_active() ? "on" : "off");
  load_tuning();
  s_window = window_create();
  window_set_background_color(s_window, GColorBlack);
  window_set_click_config_provider(s_window, click_config);
  window_set_window_handlers(s_window, (WindowHandlers){
    .load = window_load, .appear = window_appear, .unload = window_unload });
  s_cards_window = window_create();
  window_set_background_color(s_cards_window, GColorBlack);
  window_set_click_config_provider(s_cards_window, cards_click_config);
  window_set_window_handlers(s_cards_window, (WindowHandlers){ .load = cards_load, .unload = cards_unload });
  window_stack_push(s_window, true);
  app_focus_service_subscribe_handlers((AppFocusHandlers){ .did_focus = did_focus });
  start_listening();
}

static void deinit(void) {
  stop_buzz();
  mic_capture_stop();
  light(false);
  app_focus_service_unsubscribe();
  window_destroy(s_cards_window);
  window_destroy(s_window);
}

int main(void) {
  init();
  app_event_loop();
  deinit();
}
