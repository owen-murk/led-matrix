#include "art.h"
#include <JPEGDEC.h>
#include <stdlib.h>
#include <new>

struct Canvas { uint8_t *px; int w, h; };

static int onBlock(JPEGDRAW *d) {
  Canvas *c = (Canvas *)d->pUser;
  const uint8_t *src = (const uint8_t *)d->pPixels;
  for (int y = 0; y < d->iHeight && d->y + y < c->h; y++)
    for (int x = 0; x < d->iWidth && d->x + x < c->w; x++)
      memcpy(c->px + ((d->y + y) * c->w + d->x + x) * 3, src + (y * d->iWidth + x) * 4, 3);
  return 1;
}

bool decodeArt(uint8_t *jpg, int len, uint8_t *out) {
  JPEGDEC *dec = new (std::nothrow) JPEGDEC();   // ~18 KB: too big for a task stack
  if (!dec) return false;
  bool ok = false;
  Canvas c = {nullptr, 0, 0};
  if (dec->openRAM(jpg, len, onBlock)) {
    int w = dec->getWidth(), h = dec->getHeight();
    // Always decode reduced: JPEGDEC 1.8.5 swaps red and blue on full-size 4:2:0
    // images. Bigger covers stay at 64+ pixels so the averaging below has detail.
    int opt = 1, div = 2;
    static const int OPT[4] = {0, JPEG_SCALE_HALF, JPEG_SCALE_QUARTER, JPEG_SCALE_EIGHTH};
    if (dec->getJPEGType() == JPEG_MODE_PROGRESSIVE) {
      opt = 3, div = 8;   // the library can only decode these at 1/8
    } else {
      while (opt < 3 && w / (div * 2) >= 64 && h / (div * 2) >= 64) opt++, div *= 2;
    }
    c.w = w / div, c.h = h / div;
    if (c.w > 0 && c.h > 0 && c.w <= 1024 && c.h <= 1024)
      c.px = (uint8_t *)calloc(c.w * c.h, 3);
    if (c.px) {
      dec->setPixelType(RGB8888);
      dec->setUserPointer(&c);
      ok = dec->decode(0, 0, OPT[opt]);
    }
    dec->close();
  }
  if (ok)
    for (int y = 0; y < ART; y++)
      for (int x = 0; x < ART; x++) {   // box-average whatever is left down to 32x32
        int x0 = x * c.w / ART, x1 = (x + 1) * c.w / ART, y0 = y * c.h / ART, y1 = (y + 1) * c.h / ART;
        if (x1 <= x0) x1 = x0 + 1;
        if (y1 <= y0) y1 = y0 + 1;
        uint32_t s[3] = {}, n = (x1 - x0) * (y1 - y0);
        for (int j = y0; j < y1; j++)
          for (int i = x0; i < x1; i++)
            for (int k = 0; k < 3; k++) s[k] += c.px[(j * c.w + i) * 3 + k];
        for (int k = 0; k < 3; k++) out[(y * ART + x) * 3 + k] = s[k] / n;
      }
  free(c.px);
  delete dec;
  return ok;
}
