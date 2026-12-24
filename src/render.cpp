#include "render.h"
#include <ESP32-HUB75-MatrixPanel-I2S-DMA.h>
#include <time.h>
#include "config.h"
#include "palette.h"
#include "state.h"

static uint8_t frame[FRAME_BYTES], shown[FRAME_BYTES];

static MatrixPanel_I2S_DMA *startPanel() {
#ifdef NO_PANEL   // emulator builds: there is no panel hardware to drive
  return nullptr;
#endif
  // Pins from Waveshare's demos for this board (Arduino and ESP-IDF agree).
  HUB75_I2S_CFG::i2s_pins pins = {4, 5, 6, 7, 15, 16, 18, 8, 3, 42, 9, 40, 2, 41};
  HUB75_I2S_CFG c(W, H, 1, pins);
  String d = cfg("panel_driver");
  c.driver = d == "FM6126A" ? HUB75_I2S_CFG::FM6126A : d == "FM6124" ? HUB75_I2S_CFG::FM6124
           : d == "ICN2038S" ? HUB75_I2S_CFG::ICN2038S : d == "MBI5124" ? HUB75_I2S_CFG::MBI5124
           : d == "DP3246" ? HUB75_I2S_CFG::DP3246 : HUB75_I2S_CFG::SHIFTREG;
  c.clkphase = cfg("panel_clkph") == "1";
  c.i2sspeed = HUB75_I2S_CFG::HZ_16M;
  c.min_refresh_rate = 100;
  c.double_buff = true;
  auto p = new MatrixPanel_I2S_DMA(c);
  if (!p->begin()) {
    logf("panel: begin failed (free internal RAM %u)", heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    return nullptr;
  }
  return p;
}

static void localClock(View &v) {
  time_t now = time(nullptr);
  if (now < 1700000000) return;         // not synced yet: draw no clock
  tm lt;
  localtime_r(&now, &lt);
  v.hour = lt.tm_hour;
  v.minute = lt.tm_min;
}

static void drawNormal(double t) {
  static uint8_t art[ART_BYTES];
  static Palette pal;
  static double spin = 0, lastT = 0;
  bool hasArt;
  View v;
  {
    Lock l;
    int64_t now = nowMs();
    // While playing, every poll refreshes lastPlayingMs, so one test covers
    // "paused too long", "nothing playing" and "offline too long".
    hasArt = shared.hasArt;
    v.idle = shared.lastPlayingMs < 0 || now - shared.lastPlayingMs > live.idleS * 1000LL;
    v.playing = shared.playing;
    v.authFailed = shared.authFailed;
    v.frac = (double)(shared.progressMs + (shared.playing ? now - shared.fetchedMs : 0)) / shared.durationMs;
    if (!v.idle && hasArt) {
      memcpy(art, shared.art, sizeof art);
      pal = shared.pal;
    }
  }
  if (v.playing) spin = fmod(spin + (t - lastT) / SPIN_S, 1.0);   // the record stops when paused
  lastT = t;
  v.spin = spin;
  if (hasArt) v.art = art, v.pal = &pal;
  v.bright = live.bright;
  localClock(v);
  drawFrame(frame, v, t);
}

static void drawTest(int n, double t) {
  if (drawPattern(frame, n)) return;
  // Fixed frames that `device.py verify` compares with the Python simulator.
  static uint8_t art[ART_BYTES];
  static Palette pal;
  static bool ready = false;
  if (!ready) demoArt(art), pal = kmeansPalette(art), ready = true;
  View v;
  v.idle = n == 8;
  v.playing = n == 6 || n == 9;
  v.hour = 12, v.minute = 45, v.frac = 0.4;
  if (n == 9) {   // no album art: the record, spinning
    v.spin = fmod(t / SPIN_S, 1.0);
    drawFrame(frame, v, t);
    return;
  }
  v.art = art, v.pal = &pal;
  drawFrame(frame, v, 12.34);
}

void renderTask(void *) {
  MatrixPanel_I2S_DMA *panel = startPanel();
  int level = -1;
  int64_t fpsAt = nowMs();
  uint32_t fpsFrames = 0;
  TickType_t wake = xTaskGetTickCount();
  for (;;) {
    double t = esp_timer_get_time() / 1e6;
    int p = pattern;
    if (p >= 0 && nowMs() - patternSince > 600000) {
      p = -1;
      pattern = -1;
    }   // never leave a gift stuck on a test
    if (mode == MODE_UPDATING) drawUpdating(frame, otaFrac);
    else if (p >= 0) drawTest(p, t);
    else if (mode == MODE_SETUP) drawScrollText(frame, "JOIN WIFI LED-SETUP", t);
    else drawNormal(t);

    if (panel) {
      if (frames % 60 == 0) {
        int want = cfg("panel_bright").toInt();
        if (want != level) panel->setBrightness8(level = want);
      }
      const uint8_t *q = frame;
      for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++, q += 3) panel->drawPixelRGB888(x, y, q[0], q[1], q[2]);
      panel->flipDMABuffer();
    }
    {
      Lock l;
      memcpy(shown, frame, sizeof shown);
    }
    frames = frames + 1;
    if (nowMs() - fpsAt >= 2000) {
      fps = (frames - fpsFrames) * 1000.0f / (nowMs() - fpsAt);
      fpsFrames = frames;
      fpsAt = nowMs();
    }
    // 16 ms per frame = 62 fps. Always sleep a little so lower tasks run.
    if (!xTaskDelayUntil(&wake, pdMS_TO_TICKS(16))) {
      vTaskDelay(1);
      wake = xTaskGetTickCount();
    }
  }
}

void copyFrame(uint8_t *out) {
  Lock l;
  memcpy(out, shown, sizeof shown);
}
