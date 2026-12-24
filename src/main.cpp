#include <Arduino.h>
#include <esp_heap_caps.h>
#include <mbedtls/platform.h>
#include "config.h"
#include "console.h"
#include "net.h"
#include "render.h"
#include "spotify.h"
#include "state.h"

Shared shared;
SemaphoreHandle_t sharedMtx;
volatile Mode mode = MODE_NORMAL;
volatile float otaFrac = 0, fps = 0;
volatile int pattern = -1, lastHttp = 0;
volatile int64_t patternSince = 0, netBeat = 0;
volatile uint32_t frames = 0;
volatile bool wantPortal = false, wantOta = false, consoleOn = false;

static constexpr int BOOT_BTN = 0;

// Keep a freshly installed firmware on probation until healthTick() approves it.
extern "C" bool verifyRollbackLater() { return true; }

SET_LOOP_TASK_STACK_SIZE(16 * 1024);

// The core is built to put TLS buffers in internal RAM, but the panel leaves only
// about 40 KB of it free: too little for one HTTPS connection. Use PSRAM instead.
static void *tlsCalloc(size_t n, size_t size) {
  void *p = heap_caps_calloc(n, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return p ? p : heap_caps_calloc(n, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

void setup() {
  mbedtls_platform_set_calloc_free(tlsCalloc, heap_caps_free);
  Serial.begin(115200);
#if ARDUINO_USB_CDC_ON_BOOT
  Serial.setTxTimeoutMs(0);             // do not stall when no computer is listening
#endif
  pinMode(BOOT_BTN, INPUT_PULLUP);
  sharedMtx = xSemaphoreCreateMutex();
  cfgBegin();
  logf("%s firmware %s, reset reason %d", deviceId().c_str(), FW_VERSION, esp_reset_reason());
  logf("settings: tz %s, brightness %.2f, spotify %s, console %s, psram %u KB", cfg("tz").c_str(), live.bright,
       spotifyConfigured() ? "set" : "not set", cfg("con_pass").length() ? "on" : "off", (unsigned)(ESP.getPsramSize() / 1024));
  xTaskCreatePinnedToCore(renderTask, "render", 8192, nullptr, 3, nullptr, 1);
  xTaskCreatePinnedToCore(netTask, "net", 20480, nullptr, 2, nullptr, 0);
}

// BOOT button: tap = next test screen, hold 5 s = Wi-Fi setup.
static void buttonTick() {
  static int64_t down = 0;
  static bool held = false;
  bool pressed = !digitalRead(BOOT_BTN);
  if (pressed && !down) down = nowMs(), held = false;
  if (pressed && !held && nowMs() - down > 5000) {
    held = true;
    pattern = -1;
    wantPortal = true;
  }
  if (!pressed && down) {
    if (!held && nowMs() - down > 40) {
      patternSince = nowMs();
      pattern = pattern + 1 >= PATTERNS ? -1 : pattern + 1;
    }
    down = 0;
  }
}

static void watchdogTick() {
  static uint32_t seen = 0;
  static int64_t seenAt = 0;
  if (frames != seen) seen = frames, seenAt = nowMs();
  if (nowMs() - seenAt > 20000) logf("watchdog: display stalled"), delay(100), ESP.restart();
  if (mode == MODE_NORMAL && nowMs() - netBeat > 300000) logf("watchdog: network stalled"), delay(100), ESP.restart();
}

void loop() {
  buttonTick();
  healthTick();
  watchdogTick();
  consoleTick();
  delay(5);
}
