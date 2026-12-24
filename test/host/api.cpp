#include "../../src/art.h"
#include "../../src/palette.h"
extern "C" {
void t_frame(uint8_t *buf, int idle, int playing, int hour, int minute, const uint8_t *art,
             const float *pal, int n, double frac, float bright, double t) {
  Palette p; p.n = n;
  for (int i = 0; i < n * 3; i++) p.c[i / 3][i % 3] = pal[i];
  View v; v.idle = idle; v.playing = playing; v.hour = hour; v.minute = minute;
  v.art = art; v.pal = &p; v.frac = frac; v.bright = bright;
  drawFrame(buf, v, t);
}
void t_palette(const uint8_t *art, float *out) {
  Palette p = kmeansPalette(art);
  for (int i = 0; i < 15; i++) out[i] = p.c[i / 3][i % 3];
}
int t_art(uint8_t *jpg, int len, uint8_t *out) { return decodeArt(jpg, len, out); }
void t_demo(uint8_t *a) { demoArt(a); }
void t_scroll(uint8_t *b, const char *s, double t) { drawScrollText(b, s, t); }
void t_updating(uint8_t *b, float f) { drawUpdating(b, f); }
void t_vinyl(uint8_t *buf, int playing, float spin, double t) {
  View v; v.idle = false; v.playing = playing; v.hour = 12; v.minute = 45; v.frac = 0.4; v.spin = spin;
  drawFrame(buf, v, t);
}
int t_pattern(uint8_t *b, int n) { return drawPattern(b, n); }
}
