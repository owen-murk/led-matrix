#include "draw.h"
#include "fonts.h"
#include <Arduino.h>
#include <Adafruit_GFX.h>
#include <Fonts/TomThumb.h>
#include <math.h>
#include <string.h>

const Palette DEFAULT_PAL = {4, {{40, 20, 90}, {230, 80, 120}, {255, 160, 60}, {255, 230, 140}}};
const Palette GRAY_PAL = {4, {{0, 0, 0}, {18, 18, 20}, {45, 45, 50}, {85, 85, 90}}};
static const uint8_t CREAM[3] = {255, 230, 140}, TRACK[3] = {45, 30, 55};

static void put(uint8_t *buf, int x, int y, const uint8_t *c) {
  if (x >= 0 && x < W && y >= 0 && y < H) memcpy(buf + (y * W + x) * 3, c, 3);
}

static void rect(uint8_t *buf, int x, int y, int w, int h, const uint8_t *c) {
  for (int j = y; j < y + h; j++)
    for (int i = x; i < x + w; i++) put(buf, i, j, c);
}

static const uint8_t BLACK[3] = {0, 0, 0};

// The plasma is a sum of three sines that depend only on x, y and x+y, so 255
// sines per frame are enough. Phases are reduced in double: a float "seconds
// since boot" would make the animation stutter after a few days.
static void plasma(uint8_t *buf, const Palette &p, double t, float bright) {
  static float sx[W], sy[H], sd[W + H - 1];
  const double tau = 6.283185307179586;
  float a = fmod(t, tau), b = fmod(t * 0.7, tau), c = fmod(t * 0.5, tau);
  for (int x = 0; x < W; x++) sx[x] = sinf(x * 0.16f + a);
  for (int y = 0; y < H; y++) sy[y] = sinf(y * 0.28f - b);
  for (int i = 0; i < W + H - 1; i++) sd[i] = sinf(i * 0.11f + c);
  float drift = fmod(t * 0.03, 1.0);
  int n = p.n - 1;
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      float v = (sx[x] + sy[y] + sd[x + y] + 3) * (0.9f / 6) + drift;
      v -= (int)v;                    // v >= 0 here
      v = fabsf(v * 2 - 1);           // ping-pong: no seam at the palette wrap
      float f = v * n;
      int i = (int)f;
      if (i > n - 1) i = n - 1;
      float fr = f - i;
      for (int k = 0; k < 3; k++) {
        float q = (p.c[i][k] * (1 - fr) + p.c[i + 1][k] * fr) * bright;
        *buf++ = q <= 0 ? 0 : q >= 255 ? 255 : (uint8_t)q;
      }
    }
}

static int glyphIndex(char c) { return c == ':' ? 10 : c - '0'; }

static int textWidth(const char *s, const Font &f, int k) {
  int w = -k;
  for (; *s; s++) w += (f.g[glyphIndex(*s)].w + 1) * k;
  return w;
}

static void drawText(uint8_t *buf, const char *s, int x, int y, const Font &f, int k) {
  for (; *s; s++) {
    const Glyph &g = f.g[glyphIndex(*s)];
    for (int r = 0; r < f.h; r++)
      for (int c = 0; c < g.w; c++)
        if (g.rows[r] >> (g.w - 1 - c) & 1) rect(buf, x + c * k, y + r * k, k, k, CREAM);
    x += (g.w + 1) * k;
  }
}

// Shown when a song has no album art. Every LED averages 4x4 samples for smooth
// edges. Only the label turns, so the rest of the disc is worked out once.
static void vinyl(uint8_t *buf, float spin) {
  constexpr int N = 4;
  constexpr float LABEL = 6, HOLE = 1, DISC = 15.8f;
  static bool ready = false;
  static const float SHADE[3] = {34, 32, 42}, GROOVE[3] = {62, 58, 74};
  static uint16_t disc[ART][ART][3];   // brightness x 256
  auto pos = [](int led, int sample) { return led + (sample + 0.5f) / N - ART / 2; };
  if (!ready) {
    for (int y = 0; y < ART; y++)
      for (int x = 0; x < ART; x++)
        for (int s = 0; s < N * N; s++) {
          float px = pos(x, s % N), py = pos(y, s / N), r = sqrtf(px * px + py * py);
          if (r > DISC || r <= LABEL) continue;
          const float *c = fmodf(r, 3) < 1 ? GROOVE : SHADE;
          float shine = fabsf(px + py) * 0.70710678f < 0.22f * r ? 1.6f : 1;   // reflection stays still
          for (int k = 0; k < 3; k++) disc[y][x][k] += (uint16_t)(c[k] * shine * 256 / (N * N) + 0.5f);
        }
    ready = true;
  }
  float sn = sinf(spin * 6.2831853f), cs = cosf(spin * 6.2831853f);
  for (int y = 0; y < ART; y++)
    for (int x = 0; x < ART; x++) {
      float q[3] = {disc[y][x][0] / 256.0f, disc[y][x][1] / 256.0f, disc[y][x][2] / 256.0f};
      if (abs(2 * x + 1 - ART) <= 14 && abs(2 * y + 1 - ART) <= 14)
        for (int s = 0; s < N * N; s++) {
          float px = pos(x, s % N), py = pos(y, s / N), r2 = px * px + py * py;
          if (r2 > LABEL * LABEL || r2 < HOLE * HOLE) continue;
          const float *c = DEFAULT_PAL.c[py * cs - px * sn > 0 ? 2 : 1];
          for (int k = 0; k < 3; k++) q[k] += c[k] / (N * N);
        }
      uint8_t c[3] = {(uint8_t)(q[0] + 0.01f), (uint8_t)(q[1] + 0.01f), (uint8_t)(q[2] + 0.01f)};
      put(buf, ART_X + x, ART_Y + y, c);
    }
}

void drawFrame(uint8_t *buf, const View &v, double t) {
  char clk[8] = "";
  if (v.hour >= 0) snprintf(clk, sizeof clk, "%d:%02d", (v.hour + 11) % 12 + 1, v.minute % 60);

  if (v.idle) {
    plasma(buf, GRAY_PAL, t * 0.5, 1);
    if (*clk) {
      const int k = IDLE_CLOCK_SCALE;
      int tw = textWidth(clk, FONT_IDLE, k), th = FONT_IDLE.h * k;
      int x = (W - tw) / 2, y = (H - th) / 2;
      rect(buf, x - IDLE_PAD, y - IDLE_PAD, tw + 2 * IDLE_PAD, th + 2 * IDLE_PAD, BLACK);
      drawText(buf, clk, x, y, FONT_IDLE, k);
    }
  } else {
    plasma(buf, v.pal ? *v.pal : DEFAULT_PAL, t, v.playing ? v.bright : v.bright * 0.35f);
    rect(buf, BOX_X, BOX_Y, BOX_W, BOX_H, BLACK);
    if (*clk) drawText(buf, clk, ART_X + (ART - textWidth(clk, FONT_STRIP, 1)) / 2, CLK_Y, FONT_STRIP, 1);
    if (!v.art) vinyl(buf, v.spin);
    else for (int y = 0; y < ART; y++)
      memcpy(buf + ((ART_Y + y) * W + ART_X) * 3, v.art + y * ART * 3, ART * 3);
    double fr = v.frac < 0 ? 0 : v.frac > 1 ? 1 : v.frac;
    rect(buf, ART_X, BAR_Y, ART, BAR_H, TRACK);
    rect(buf, ART_X, BAR_Y, (int)(ART * fr), BAR_H, CREAM);
  }
  if (v.authFailed) {
    const uint8_t red[3] = {255, 0, 0};
    put(buf, 62, 62, red);
  }
}

// TomThumb is a proportional 3x5 font; y is the baseline.
static int tinyText(uint8_t *buf, const char *s, int x, int y) {
  for (; *s; s++) {
    if (*s < TomThumb.first || *s > TomThumb.last) continue;
    const GFXglyph &g = TomThumb.glyph[*s - TomThumb.first];
    const uint8_t *bits = TomThumb.bitmap + g.bitmapOffset;
    if (buf)
      for (int i = 0; i < g.width * g.height; i++)
        if (bits[i >> 3] & (0x80 >> (i & 7)))
          put(buf, x + g.xOffset + i % g.width, y + g.yOffset + i / g.width, CREAM);
    x += g.xAdvance;
  }
  return x;
}

void drawScrollText(uint8_t *buf, const char *txt, double t) {
  plasma(buf, GRAY_PAL, t * 0.5, 1);
  rect(buf, 0, 27, W, 9, BLACK);
  int span = tinyText(nullptr, txt, 0, 0) + W;
  tinyText(buf, txt, W - (int)fmod(t * 18, span), 34);
}

void drawUpdating(uint8_t *buf, float frac) {
  memset(buf, 0, FRAME_BYTES);
  int w = tinyText(nullptr, "UPDATING", 0, 0);
  tinyText(buf, "UPDATING", (W - w) / 2, 30);
  rect(buf, 16, 35, 32, 2, TRACK);
  rect(buf, 16, 35, (int)(32 * (frac < 0 ? 0 : frac > 1 ? 1 : frac)), 2, CREAM);
}

void demoArt(uint8_t *a) {
  for (int y = 0; y < ART; y++)
    for (int x = 0; x < ART; x++) {
      *a++ = x * 8;
      *a++ = y * 8;
      *a++ = (x ^ y) * 8;
    }
}

bool drawPattern(uint8_t *buf, int n) {
  static const uint8_t C[4][3] = {{255, 0, 0}, {0, 255, 0}, {0, 0, 255}, {128, 128, 128}};
  memset(buf, 0, FRAME_BYTES);
  switch (n) {
    case 0:  // orientation + wiring: white edge, a colored block in each corner
      for (int i = 0; i < W; i++) {
        put(buf, i, 0, C[3]); put(buf, i, H - 1, C[3]);
        put(buf, 0, i, C[3]); put(buf, W - 1, i, C[3]);
      }
      rect(buf, 2, 2, 10, 10, C[0]);              // top left red
      rect(buf, W - 12, 2, 10, 10, C[1]);         // top right green
      rect(buf, 2, H - 12, 10, 10, C[2]);         // bottom left blue
      rect(buf, W - 12, H - 12, 10, 10, CREAM);   // bottom right cream
      return true;
    case 1: case 2: case 3:  // solid red, green, blue
      rect(buf, 0, 0, W, H, C[n - 1]);
      return true;
    case 4:  // diagonal lines: shows swapped rows and ghosting
      for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) if ((x + y) % 8 == 0) put(buf, x, y, C[3]);
      return true;
    case 5:  // gradients: shows color depth and flicker
      for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
          uint8_t c[3] = {0, 0, 0}, q = x * 4;
          int band = y / 16;
          if (band == 3) c[0] = c[1] = c[2] = q; else c[band] = q;
          put(buf, x, y, c);
        }
      return true;
  }
  return false;
}
