// State shared by the network, render and console tasks. Hold the lock only to copy.
#pragma once
#include <Arduino.h>
#include <esp_timer.h>
#include "draw.h"

enum Mode : uint8_t { MODE_NORMAL, MODE_SETUP, MODE_UPDATING };

struct Shared {
  uint8_t art[ART_BYTES];
  bool hasArt = false;
  Palette pal;
  int64_t progressMs = 0, durationMs = 1, fetchedMs = 0;
  int64_t lastPlayingMs = -1;           // -1: playback never seen since boot
  bool playing = false, authFailed = false;
};
extern Shared shared;
extern SemaphoreHandle_t sharedMtx;
struct Lock {
  Lock() { xSemaphoreTake(sharedMtx, portMAX_DELAY); }
  ~Lock() { xSemaphoreGive(sharedMtx); }
};
inline int64_t nowMs() { return esp_timer_get_time() / 1000; }

extern volatile Mode mode;
extern volatile float otaFrac;
extern volatile int pattern;            // -1 normal, 0.. test screens (see render.cpp)
extern volatile int64_t patternSince;
extern volatile uint32_t frames;
extern volatile float fps;
extern volatile int lastHttp;           // last HTTP status, or a negative error
extern volatile int64_t netBeat;        // last time the network task was seen alive
extern volatile bool wantPortal, wantOta, consoleOn;
