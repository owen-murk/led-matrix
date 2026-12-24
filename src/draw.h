// Pure drawing code: no Arduino or panel calls, so tests can run it on a laptop
// and compare it with tools/sim/spotify_matrix.py.
#pragma once
#include <stdint.h>

constexpr int W = 64, H = 64;
constexpr int ART = 32, B = 1, CLK_H = 5, BAR_H = 1;
constexpr int BOX_W = ART + 2 * B;
constexpr int BOX_H = B + CLK_H + B + ART + B + BAR_H + B;
constexpr int BOX_X = (W - BOX_W) / 2, BOX_Y = (H - BOX_H) / 2;
constexpr int CLK_Y = BOX_Y + B;
constexpr int ART_X = BOX_X + B, ART_Y = CLK_Y + CLK_H + B;
constexpr int BAR_Y = ART_Y + ART + B;
constexpr int IDLE_CLOCK_SCALE = 2, IDLE_PAD = 1;
constexpr double SPIN_S = 4;       // seconds per turn of the record
constexpr int FRAME_BYTES = W * H * 3, ART_BYTES = ART * ART * 3;

struct Palette { int n; float c[5][3]; };
extern const Palette DEFAULT_PAL, GRAY_PAL;

struct View {
  bool idle = true;
  bool playing = false;
  bool authFailed = false;
  int hour = -1, minute = 0;      // hour < 0: time not known yet, draw no clock
  const uint8_t *art = nullptr;   // 32x32 RGB; null: draw the vinyl record instead
  const Palette *pal = nullptr;   // null: default palette
  float spin = 0;                 // record position, 0..1 of a turn
  double frac = 0;                // playback progress 0..1
  float bright = 0.7f;
};

void drawFrame(uint8_t *buf, const View &v, double t);
void drawScrollText(uint8_t *buf, const char *txt, double t);
void drawUpdating(uint8_t *buf, float frac);
bool drawPattern(uint8_t *buf, int n);   // false when n is past the last pattern
void demoArt(uint8_t *art);              // fixed image for pixel comparisons
