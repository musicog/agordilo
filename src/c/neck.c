#include "neck.h"

#ifdef PBL_ROUND

#define CENTRE_X 130
#define NUT_Y 128
#define FIFTH_Y 180  // where the short 5th string's side of the neck begins

#define COLOR_QUIET GColorLightGray
#define COLOR_MOVE GColorChromeYellow
#define COLOR_TUNED GColorGreen

// The system draws its microphone indicator over the bottom of the screen: a dome with
// this centre and a radius of 83 (measured in a screenshot). The rim goes around it.
#define BODY_Y 307
#define RIM_RADIUS 88

// By string, 5th first: its place at the nut, its peg's height, the post its string is
// wound on and the peg's knob.
static const int16_t s_nut_x[] = { 118, 123, 128, 133, 138 };
static const int16_t s_peg_y[] = { 183, 102, 61, 61, 102 };
static const int16_t s_post_x[] = { 118, 117, 119, 141, 143 };
static const int16_t s_knob_x[] = { 103, 101, 101, 159, 159 };

typedef enum {
  STRING_STAYS,
  STRING_MOVES,
  STRING_TUNED,
} StringState;

static StringState state_of(const NeckView *v, int i) {
  if (v->tuning->midi[i] != v->place[i]) return STRING_MOVES;
  return v->tuned && v->tuned[i] ? STRING_TUNED : STRING_STAYS;
}

static void text(GContext *ctx, const char *s, const char *font_key, GColor color, GRect box, GTextAlignment align) {
  graphics_context_set_text_color(ctx, color);
  graphics_draw_text(ctx, s, fonts_get_system_font(font_key), box, GTextOverflowModeWordWrap, align, NULL);
}

static void line(GContext *ctx, int x0, int y0, int x1, int y1, int width, GColor color) {
  graphics_context_set_stroke_color(ctx, color);
  graphics_context_set_stroke_width(ctx, width);
  graphics_draw_line(ctx, GPoint(x0, y0), GPoint(x1, y1));
}

static void arrow(GContext *ctx, int x, int y, bool up, GColor color) {
  const int tip = up ? y - 8 : y + 8, tail = up ? y + 8 : y - 8, back = up ? 4 : -4;
  line(ctx, x, tip, x, tail, 3, color);
  line(ctx, x, tip, x - 4, tip + back, 3, color);
  line(ctx, x, tip, x + 4, tip + back, 3, color);
}

static void draw_wood(GContext *ctx) {
  // The right half of the head, top to nut; the left mirrors it.
  static const GPoint half[] = { { 0, 31 }, { 4, 36 }, { 11, 36 }, { 17, 41 }, { 19, 53 }, { 17, 66 },
                                 { 13, 80 }, { 17, 91 }, { 19, 102 }, { 16, 114 }, { 12, 128 } };
  enum { HALF = ARRAY_LENGTH(half) };
  GPoint points[2 * HALF];
  for (int i = 0; i < HALF; i++) {
    points[i] = GPoint(CENTRE_X + half[i].x, half[i].y);
    points[2 * HALF - 1 - i] = GPoint(CENTRE_X + 1 - half[i].x, half[i].y);
  }
  GPath head = { .num_points = 2 * HALF, .points = points };
  graphics_context_set_fill_color(ctx, GColorDarkGray);
  gpath_draw_filled(ctx, &head);
  const int bottom = BODY_Y - RIM_RADIUS + 2;
  graphics_fill_rect(ctx, GRect(119, NUT_Y, 23, bottom - NUT_Y), 0, GCornerNone);
  graphics_fill_rect(ctx, GRect(114, FIFTH_Y, 6, bottom - FIFTH_Y), 2, GCornerTopLeft);
  static const uint8_t frets[] = { 12, 24, 35, 45, 55, 64, 73, 81, 89 };
  for (unsigned i = 0; i < ARRAY_LENGTH(frets); i++) {
    const int y = NUT_Y + frets[i];
    line(ctx, y > FIFTH_Y ? 114 : 119, y, 141, y, 1, GColorBlack);
  }
  line(ctx, 119, NUT_Y, 141, NUT_Y, 2, GColorWhite);
}

static GPoint around_body(int radius, int degrees) {
  const int32_t a = degrees * TRIG_MAX_ANGLE / 360;
  return GPoint(CENTRE_X + radius * sin_lookup(a) / TRIG_MAX_RATIO, BODY_Y - radius * cos_lookup(a) / TRIG_MAX_RATIO);
}

static void draw_body(GContext *ctx, bool listening) {
  const GPoint centre = GPoint(CENTRE_X, BODY_Y);
  graphics_context_set_fill_color(ctx, listening ? GColorBlack : GColorWhite);
  graphics_fill_circle(ctx, centre, RIM_RADIUS);
  graphics_context_set_stroke_color(ctx, GColorLightGray);
  graphics_context_set_stroke_width(ctx, 3);
  graphics_draw_circle(ctx, centre, RIM_RADIUS);
  for (int degrees = 16; degrees <= 46; degrees += 10) {
    for (int side = -1; side <= 1; side += 2) {
      const GPoint out = around_body(RIM_RADIUS + 5, side * degrees), in = around_body(RIM_RADIUS - 1, side * degrees);
      line(ctx, out.x, out.y, in.x, in.y, 3, GColorLightGray);
    }
  }
}

static void draw_string(GContext *ctx, const NeckView *v, int i) {
  const Tuning *t = v->tuning;
  const StringState st = state_of(v, i);
  const bool active = i == v->active;
  const GColor color = st == STRING_MOVES ? COLOR_MOVE : st == STRING_TUNED ? COLOR_TUNED
                     : active ? GColorWhite : COLOR_QUIET;
  const int width = active ? 3 : 1, y = s_peg_y[i];
  line(ctx, s_post_x[i], y, s_knob_x[i], y, active || st != STRING_STAYS ? 3 : 1, color);
  if (i > 0) line(ctx, s_nut_x[i], NUT_Y, s_post_x[i], y, width, color);
  line(ctx, s_nut_x[i], i > 0 ? NUT_Y : y, s_nut_x[i], BODY_Y - RIM_RADIUS, width, color);
  graphics_context_set_fill_color(ctx, color);
  graphics_fill_circle(ctx, GPoint(s_knob_x[i], y), active ? 8 : st == STRING_STAYS ? 4 : 6);
  graphics_fill_circle(ctx, GPoint(s_post_x[i], y), 2);

  // Beside the peg: the note, and how to get there. For the string being heard, black on
  // a tag in its colour, to be found at a glance and in poor light.
  const bool left = s_knob_x[i] < CENTRE_X;
  const GTextAlignment align = left ? GTextAlignmentRight : GTextAlignmentLeft;
  const int x = left ? 0 : 170, w = 90, top = y - 28;
  char note[4], below[16];
  tuning_letter(t, i, t->midi[i], note);
  const int number = i == 0 ? t->num_strings : t->num_strings - i;
  static const char *const ordinals[] = { "1st", "2nd", "3rd", "4th", "5th" };
  const int steps = t->midi[i] - v->place[i];
  if (st == STRING_MOVES) {
    char was[4];
    tuning_letter(t, i, v->place[i], was);
    snprintf(below, sizeof(below), "%s, was %s", ordinals[number - 1], was);
  } else {
    snprintf(below, sizeof(below), "%s", ordinals[number - 1]);
  }
  if (active) {
    int tag_w = graphics_text_layout_get_content_size(below, fonts_get_system_font(FONT_KEY_GOTHIC_18), GRect(0, 0, 120, 22),
                                                      GTextOverflowModeWordWrap, GTextAlignmentLeft).w + 12;
    if (tag_w < 44) tag_w = 44;
    graphics_context_set_fill_color(ctx, color);
    graphics_fill_rect(ctx, GRect(left ? w + 6 - tag_w : x - 6, y - 21, tag_w, 41), 6, GCornersAll);
  }
  if (st == STRING_MOVES) {
    char count[4];
    snprintf(count, sizeof(count), "%d", abs(steps) % 100);
    const int note_w = note[1] ? 28 : 17;
    const int x0 = left ? w - note_w - 28 : x;
    text(ctx, note, FONT_KEY_GOTHIC_28_BOLD, active ? GColorBlack : GColorWhite, GRect(x0, top, note_w + 2, 32), GTextAlignmentLeft);
    arrow(ctx, x0 + note_w + 8, top + 18, steps > 0, active ? GColorBlack : color);
    text(ctx, count, FONT_KEY_GOTHIC_24_BOLD, active ? GColorBlack : color, GRect(x0 + note_w + 15, top + 3, 16, 28), GTextAlignmentLeft);
  } else {
    text(ctx, note, FONT_KEY_GOTHIC_28_BOLD, active ? GColorBlack : st == STRING_TUNED ? COLOR_TUNED : COLOR_QUIET,
         GRect(x, top, w, 32), align);
  }
  text(ctx, below, FONT_KEY_GOTHIC_18, active ? GColorBlack : COLOR_QUIET, GRect(x, y - 2, w, 22), align);
}

// The tuning as players write it, 5th string first.
static void draw_spelling(GContext *ctx, const NeckView *v) {
  const Tuning *t = v->tuning;
  GFont font = fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD);
  char notes[TUNING_MAX_STRINGS][4];
  int widths[TUNING_MAX_STRINGS], sum = 0;
  for (int i = 0; i < t->num_strings; i++) {
    tuning_letter(t, i, t->midi[i], notes[i]);
    widths[i] = graphics_text_layout_get_content_size(notes[i], font, GRect(0, 0, 60, 30),
                                                      GTextOverflowModeWordWrap, GTextAlignmentLeft).w;
    sum += widths[i];
  }
  const bool tight = sum > 70;  // sharps
  const int gap = tight ? 3 : 6, pad = tight ? 6 : 10;
  sum += (t->num_strings - 1) * gap;
  int x = 56 - sum / 2;
  graphics_context_set_fill_color(ctx, GColorDarkGray);
  graphics_fill_rect(ctx, GRect(x - pad, 131, sum + 2 * pad, 26), 13, GCornersAll);
  for (int i = 0; i < t->num_strings; i++) {
    const StringState st = state_of(v, i);
    text(ctx, notes[i], FONT_KEY_GOTHIC_24_BOLD,
         st == STRING_MOVES ? COLOR_MOVE : st == STRING_TUNED ? COLOR_TUNED : GColorWhite,
         GRect(x, 127, widths[i] + 4, 28), GTextAlignmentLeft);
    x += widths[i] + gap;
  }
}

static void draw_words(GContext *ctx, const NeckView *v) {
  const int x = 146, w = 104;
  int foot_y = 176;
  if (v->number) {
    text(ctx, v->number, FONT_KEY_BITHAM_30_BLACK, v->say_color, GRect(x, 130, w, 34), GTextAlignmentCenter);
    text(ctx, v->say, FONT_KEY_GOTHIC_24, v->say_color, GRect(x, 160, w, 28), GTextAlignmentCenter);
    foot_y = 188;
  } else {
    const bool two_lines = strchr(v->say, '\n') != NULL;
    text(ctx, v->say, two_lines ? FONT_KEY_GOTHIC_18 : FONT_KEY_GOTHIC_24_BOLD, v->say_color,
         GRect(x, two_lines ? 132 : 140, w, 42), GTextAlignmentCenter);
  }
  if (v->foot) text(ctx, v->foot, FONT_KEY_GOTHIC_18, COLOR_QUIET, GRect(x, foot_y, w - 6, 24), GTextAlignmentCenter);
  for (int i = 0; i < v->num_dots; i++) {
    const GPoint c = GPoint(195 + (2 * i - v->num_dots + 1) * 15 / 2, 208);
    if (i == v->dot) {
      graphics_context_set_fill_color(ctx, GColorWhite);
      graphics_fill_circle(ctx, c, 5);
    } else {
      graphics_context_set_stroke_color(ctx, COLOR_QUIET);
      graphics_context_set_stroke_width(ctx, 1);
      graphics_draw_circle(ctx, c, 4);
    }
  }
}

void neck_draw(GContext *ctx, const NeckView *v) {
  text(ctx, v->title, FONT_KEY_GOTHIC_24_BOLD, GColorWhite, GRect(0, 0, 260, 28), GTextAlignmentCenter);
  draw_wood(ctx);
  draw_body(ctx, v->listening);
  draw_spelling(ctx, v);
  for (int i = 0; i < v->tuning->num_strings; i++) {
    if (i != v->active) draw_string(ctx, v, i);
  }
  if (v->active >= 0) draw_string(ctx, v, v->active);  // on top of its neighbours
  draw_words(ctx, v);
  graphics_context_set_stroke_width(ctx, 1);
}

#endif
