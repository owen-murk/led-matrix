#include "net.h"
#include <ArduinoJson.h>
#include <ESPmDNS.h>
#include <WiFi.h>
#include <WiFiManager.h>
#include <esp_crt_bundle.h>
#include <esp_https_ota.h>
#include <esp_ota_ops.h>
#include <esp_sntp.h>
#include <esp_wifi.h>
#include <mbedtls/sha256.h>
#include "config.h"
#include "http.h"
#include "renew.h"
#include "spotify.h"
#include "state.h"

static const char *AP_NAME = "LED-Setup";
static constexpr int64_t DAY = 86400000LL;

// ---------- Wi-Fi ----------

static bool waitConnected(int seconds) {
  for (int i = 0; i < seconds * 10; i++) {
    if (WiFi.status() == WL_CONNECTED) return true;
    netBeat = nowMs();
    delay(100);
  }
  return false;
}

static bool connectSaved() {
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  wifi_config_t c = {};
  esp_wifi_get_config(WIFI_IF_STA, &c);
  if (c.sta.ssid[0]) {
    // The first try after a power cut or reset can fail, so start afresh a few times.
    for (int i = 0; i < 4; i++) {
      WiFi.begin();
      if (waitConnected(10)) return true;
      WiFi.disconnect();
      delay(500);
    }
  }
  String ssid = cfg("wifi_ssid");       // preloaded by provision.py
  if (ssid.length() && ssid != (const char *)c.sta.ssid) {
    WiFi.begin(ssid.c_str(), cfg("wifi_pass").c_str());
    if (waitConnected(20)) return true;
    // Do not let a preloaded network that is not here replace a good saved one.
    if (c.sta.ssid[0]) esp_wifi_set_config(WIFI_IF_STA, &c);
  }
  return false;
}

static const char *ZONES[][2] = {
  {"Eastern", "EST5EDT,M3.2.0,M11.1.0"},   {"Central", "CST6CDT,M3.2.0,M11.1.0"},
  {"Mountain", "MST7MDT,M3.2.0,M11.1.0"},  {"Arizona", "MST7"},
  {"Pacific", "PST8PDT,M3.2.0,M11.1.0"},   {"Alaska", "AKST9AKDT,M3.2.0,M11.1.0"},
  {"Hawaii", "HST10"}};

// Shows the LED-Setup network until someone saves working Wi-Fi details. With
// timeoutS the portal closes after that long without a visitor, so a frame that
// booted faster than the router after a power cut goes back to its saved network.
static void portal(int timeoutS) {
  logf("wifi: setup portal open");
  mode = MODE_SETUP;
  while (consoleOn) delay(20);          // both use port 80
  String cur = cfg("tz"), opts;
  for (auto &z : ZONES)
    opts += String("<option value='") + z[1] + "'" + (cur == z[1] ? " selected" : "") + ">" + z[0] + "</option>";
  String html = "<br><label>Time zone</label><select onchange=\"document.getElementById('tz').value=this.value\">" +
                opts + "</select><style>#tz{display:none}label[for=tz]{display:none}</style>";
  auto wm = std::make_unique<WiFiManager>();
  WiFiManagerParameter pick(html.c_str());
  WiFiManagerParameter tz("tz", "", cur.c_str(), 60);
  WiFiManagerParameter br("bright", "Background brightness (10-100)", String((int)(live.bright * 100 + .5f)).c_str(), 4,
                          "type='number' min='10' max='100'");
  wm->addParameter(&pick);
  wm->addParameter(&tz);
  wm->addParameter(&br);
  auto save = [&] {
    cfgSet("tz", tz.getValue());
    int b = atoi(br.getValue());
    if (b >= 10 && b <= 100) cfgSet("brightness", String(b / 100.0f, 2));
  };
  wm->setSaveParamsCallback(save);
  wm->setSaveConfigCallback(save);
  wm->setWebServerCallback([&] {        // the open setup network must not accept firmware or a wipe
    for (const char *u : {"/u", "/update", "/erase"})
      wm->server->on(u, [&] { wm->server->send(404, "text/plain", "Not found"); });
  });
  std::vector<const char *> menu = {"wifi"};
  wm->setMenu(menu);
  wm->setTitle("LED Matrix");
  wm->setDebugOutput(false);
  wm->setConnectTimeout(20);
  wm->setSaveConnectTimeout(20);
  wm->setConfigPortalTimeout(timeoutS);
  // WiFiManager's own waiting loop never sleeps, which starves this core until the
  // task watchdog restarts the board. So run the loop here and rest on every pass.
  wm->setConfigPortalBlocking(false);
  bool ok = wm->startConfigPortal(AP_NAME);
  while (!ok && wm->getConfigPortalActive()) {
    int64_t t0 = nowMs();
    ok = wm->process();
    // A long pass that did not connect was probably a wrong password. Stop
    // retrying it: the radio would keep leaving the setup network's channel.
    if (!ok && nowMs() - t0 > 5000 && WiFi.status() != WL_CONNECTED) WiFi.disconnect();
    netBeat = nowMs();
    delay(10);
  }
  logf("wifi: setup portal closed (%s)", ok ? "connected" : "no change");
  mode = MODE_NORMAL;
  netBeat = nowMs();
}

static bool hasSavedWifi() {
  wifi_config_t c = {};
  esp_wifi_get_config(WIFI_IF_STA, &c);
  return c.sta.ssid[0] || cfg("wifi_ssid").length();
}

static void onConnected() {
  logf("wifi: connected, %s, %d dBm", WiFi.localIP().toString().c_str(), WiFi.RSSI());
  static bool once = false;
  if (!once) {
    once = true;
    esp_sntp_set_sync_interval(DAY);
    MDNS.begin(deviceId().c_str());
    MDNS.addService("http", "tcp", 80);
  }
  configTzTime(cfg("tz").c_str(), "pool.ntp.org", "time.google.com");
}

// ---------- firmware updates ----------

static bool newer(const char *a, const char *b) {
  int x[3] = {}, y[3] = {};
  sscanf(a, "%d.%d.%d", x, x + 1, x + 2);
  sscanf(b, "%d.%d.%d", y, y + 1, y + 2);
  for (int i = 0; i < 3; i++) if (x[i] != y[i]) return x[i] > y[i];
  return false;
}

static bool shaMatches(const esp_partition_t *p, int len, const char *want) {
  mbedtls_sha256_context s;
  mbedtls_sha256_init(&s);
  mbedtls_sha256_starts(&s, 0);
  std::vector<uint8_t> buf(4096);
  for (int at = 0; at < len; at += buf.size()) {
    size_t n = std::min<int>(buf.size(), len - at);
    if (esp_partition_read(p, at, buf.data(), n) != ESP_OK) return false;
    mbedtls_sha256_update(&s, buf.data(), n);
  }
  uint8_t d[32];
  char hex[65];
  mbedtls_sha256_finish(&s, d);
  mbedtls_sha256_free(&s);
  for (int i = 0; i < 32; i++) sprintf(hex + i * 2, "%02x", d[i]);
  return !strcasecmp(hex, want);
}

static bool install(const char *url, const char *sha) {
  esp_http_client_config_t h = {};
  h.url = url;
  h.timeout_ms = 15000;
  h.buffer_size = 4096;
  h.buffer_size_tx = 4096;
  h.crt_bundle_attach = esp_crt_bundle_attach;
  h.keep_alive_enable = true;
  esp_https_ota_config_t c = {};
  c.http_config = &h;
  esp_https_ota_handle_t o = nullptr;
  const esp_partition_t *dst = esp_ota_get_next_update_partition(nullptr);
  if (esp_https_ota_begin(&c, &o) != ESP_OK) return false;
  int total = esp_https_ota_get_image_size(o);
  esp_err_t e;
  while ((e = esp_https_ota_perform(o)) == ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
    netBeat = nowMs();
    if (total > 0) otaFrac = (float)esp_https_ota_get_image_len_read(o) / total;
  }
  if (e != ESP_OK || !esp_https_ota_is_complete_data_received(o) ||
      !shaMatches(dst, esp_https_ota_get_image_len_read(o), sha)) {
    esp_https_ota_abort(o);
    return false;
  }
  return esp_https_ota_finish(o) == ESP_OK;
}

static bool otaCheck() {
  String url = cfg("ota_url");
  if (!url.length()) return true;
  Resp r;
  if (!httpReq(HTTP_METHOD_GET, url.c_str(), {}, "", r, 4096) || r.status != 200) {
    logf("update: manifest unavailable (%d)", lastHttp);
    return false;
  }
  JsonDocument d;
  if (deserializeJson(d, r.body)) return false;
  const char *ver = d["version"] | "", *bin = d["url"] | "", *sha = d["sha256"] | "";
  if (!newer(ver, FW_VERSION)) return true;
  if (strncmp(bin, "https://", 8) || strlen(sha) != 64) {
    logf("update: bad manifest");
    return true;
  }
  // A build that keeps rolling back is tried 3 times, then ignored.
  int n = cfg("ota_try") == ver ? cfg("ota_n").toInt() : 0;
  if (n >= 3) {
    logf("update: skipping %s, it failed %d times", ver, n);
    return true;
  }
  logf("update: installing %s", ver);
  mode = MODE_UPDATING;
  otaFrac = 0;
  bool ok = install(bin, sha);
  if (ok) {
    cfgSet("ota_try", ver);
    cfgSet("ota_n", String(n + 1));
    delay(300);
    ESP.restart();
  }
  mode = MODE_NORMAL;
  logf("update: download failed");
  return false;
}

void healthTick() {
  static bool done = false;
  if (done) return;
  esp_ota_img_states_t st;
  if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &st) != ESP_OK || st != ESP_OTA_IMG_PENDING_VERIFY) {
    done = true;
    return;
  }
  bool online = WiFi.status() == WL_CONNECTED && (time(nullptr) > 1700000000 || lastHttp > 0);
  if (nowMs() > 10000 && frames > 200 && online) {
    esp_ota_mark_app_valid_cancel_rollback();
    logf("update: %s confirmed working", FW_VERSION);
    done = true;
  } else if (nowMs() > 60000) {
    logf("update: %s not healthy, rolling back", FW_VERSION);
    delay(200);
    esp_ota_mark_app_invalid_rollback_and_reboot();
    done = true;                        // only reached if there is nothing to roll back to
  }
}

// ---------- diagnostics ----------

static const char *authState() {
  Lock l;
  return !spotifyConfigured() ? "not_set_up" : shared.authFailed ? "failed" : "ok";
}

String statusJson() {
  JsonDocument d;
  d["device"] = deviceId();
  d["version"] = FW_VERSION;
  d["uptime_s"] = nowMs() / 1000;
  d["reset_reason"] = (int)esp_reset_reason();
  d["last_http"] = (int)lastHttp;
  d["auth"] = authState();
  time_t now = time(nullptr);
  long at = cfg("sp_auth_at").toInt();
  if (at > 0 && now > 1700000000) d["spotify_signin_days_left"] = 180 - (long)(now - at) / 86400;
  d["free_heap"] = esp_get_free_heap_size();
  d["free_internal"] = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  d["min_internal"] = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
  d["psram"] = ESP.getPsramSize();
  d["flash"] = ESP.getFlashChipSize();
  d["fps"] = (float)fps;
  d["rssi"] = WiFi.RSSI();
  d["ip"] = WiFi.localIP().toString();
  d["slot"] = esp_ota_get_running_partition()->label;
  if (now > 1700000000) d["time"] = now;
  {
    Lock l;
    d["playing"] = shared.playing;
    d["has_art"] = shared.hasArt;
  }
  String s;
  serializeJson(d, s);
  return s;
}

static void heartbeat() {
  static int64_t due = 0;
  static String last;
  String url = cfg("webhook_url"), state = authState();
  if (!url.length()) return;
  bool changed = last.length() && state != last;
  if (nowMs() < due && !changed) return;
  last = state;
  due = nowMs() + 6 * 3600 * 1000LL;
  Resp r;
  httpReq(HTTP_METHOD_POST, url.c_str(), {{"Content-Type", "application/json"}}, statusJson().c_str(), r, 4096);
}

// ---------- task ----------

void netTask(void *) {
  WiFi.setHostname(deviceId().c_str());
  WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t e) {
    int r = e.wifi_sta_disconnected.reason;
    logf("wifi: disconnected, reason %d (%s)", r, WiFi.disconnectReasonName((wifi_err_reason_t)r));
  }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  bool up = false;
  int64_t downSince = nowMs(), otaDue = 0;
  bool first = true;
  for (;;) {
    netBeat = nowMs();
    if (wantPortal) {
      wantPortal = false;
      portal(300);
      up = false;
      downSince = nowMs();
    }
    if (WiFi.status() != WL_CONNECTED) {
      if (up) logf("wifi: connection lost"), up = false, downSince = nowMs();
      // First boot: 20 s, then the portal. Later drops: let it reconnect for 5
      // minutes before showing the setup screen to someone listening to music.
      if (first || nowMs() - downSince > 300000) {
        first = false;
        if (!connectSaved()) portal(hasSavedWifi() ? 180 : 0);
      }
      delay(200);
      continue;
    }
    if (!up) {
      up = true;
      first = false;
      onConnected();
    }
    if (wantOta || nowMs() >= otaDue) {
      wantOta = false;
      otaDue = nowMs() + (otaCheck() ? DAY : 3600000);
    }
    renewTick();
    spotifyTick();
    heartbeat();
    delay(50);
  }
}
