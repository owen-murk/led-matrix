#include "config.h"
#include <Preferences.h>
#include <esp_mac.h>
#include <stdarg.h>

Live live;
static Preferences prefs;
static SemaphoreHandle_t mtx, logMtx;

struct Key { const char *name, *def; bool secret; };
static const Key KEYS[] = {            // names: 15 characters at most (NVS limit)
  {"wifi_ssid", "", false}, {"wifi_pass", "", true},
  {"sp_client_id", "", true}, {"sp_secret", "", true}, {"sp_refresh", "", true},
  {"sp_auth_at", "0", false},           // unix time the user signed in to Spotify
  {"renew_url", "", false}, {"renew_key", "", true},   // where to collect a renewed login
  {"tz", "CST6CDT,M3.2.0,M11.1.0", false},
  {"brightness", "0.7", false},         // plasma brightness 0-1
  {"panel_bright", "160", false},       // whole-panel brightness 0-255
  {"panel_driver", "FM6126A", false},   // Waveshare's demos use FM6126A
  {"panel_clkph", "0", false},
  {"poll_s", "3", false}, {"idle_s", "300", false},
  {"ota_url", "", false}, {"webhook_url", "", true},
  {"con_pass", "", true},               // console password; empty = console off
  {"ota_try", "", false}, {"ota_n", "0", false},
};

static const Key *find(const char *k) {
  for (auto &e : KEYS) if (!strcmp(e.name, k)) return &e;
  return nullptr;
}

const char *cfgKey(int i) { return i < (int)(sizeof KEYS / sizeof *KEYS) ? KEYS[i].name : nullptr; }
bool cfgIsSecret(const char *k) { auto e = find(k); return !e || e->secret; }

String cfg(const char *k) {
  auto e = find(k);
  if (!e) return "";
  xSemaphoreTake(mtx, portMAX_DELAY);
  String v = prefs.isKey(k) ? prefs.getString(k, e->def) : String(e->def);
  xSemaphoreGive(mtx);
  return v;
}

static void refresh() {
  live.bright = constrain(cfg("brightness").toFloat(), 0.0f, 1.0f);
  live.pollS = constrain(cfg("poll_s").toInt(), 1, 3600);
  live.idleS = constrain(cfg("idle_s").toInt(), 5, 86400);
}

bool cfgSet(const char *k, const String &v) {
  if (!find(k) || v.length() > 1500) return false;
  String key = k;
  float f = v.toFloat();
  bool number = v.length() && (isdigit(v[0]) || v[0] == '.');
  if (key == "brightness" && (!number || f > 1)) return false;
  if (key == "panel_bright" && (!number || f > 255)) return false;
  if ((key == "poll_s" || key == "idle_s") && (!number || f < 1)) return false;
  if (key == "tz" && !v.length()) return false;
  if (cfg(k) == v) return true;         // spare the flash
  xSemaphoreTake(mtx, portMAX_DELAY);
  // putString returns the length written, which is 0 for an empty string.
  bool ok = prefs.putString(k, v) == v.length();
  xSemaphoreGive(mtx);
  refresh();
  return ok;
}

void cfgBegin() {
  mtx = xSemaphoreCreateMutex();
  logMtx = xSemaphoreCreateMutex();
  prefs.begin("cfg", false);
  refresh();
}

String deviceId() {
  uint8_t m[6];
  esp_read_mac(m, ESP_MAC_WIFI_STA);
  char s[16];
  snprintf(s, sizeof s, "led-%02x%02x%02x", m[3], m[4], m[5]);
  return s;
}

static char ring[6000];
static size_t head;
static bool wrapped;

void logf(const char *fmt, ...) {
  char line[220];
  int n = snprintf(line, sizeof line, "[%lu] ", millis() / 1000);
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line + n, sizeof line - n - 1, fmt, ap);
  va_end(ap);
  strcat(line, "\n");
  Serial.print(line);
  xSemaphoreTake(logMtx, portMAX_DELAY);
  for (char *p = line; *p; p++) {
    ring[head++] = *p;
    if (head == sizeof ring) head = 0, wrapped = true;
  }
  xSemaphoreGive(logMtx);
}

String logText() {
  String s;
  s.reserve(sizeof ring + 1);
  xSemaphoreTake(logMtx, portMAX_DELAY);
  if (wrapped) s.concat(ring + head, sizeof ring - head);
  s.concat(ring, head);
  xSemaphoreGive(logMtx);
  return s;
}
