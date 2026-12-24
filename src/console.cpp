#include "console.h"
#include <Update.h>
#include <WebServer.h>
#include <WiFi.h>
#include "config.h"
#include "net.h"
#include "render.h"
#include "spotify.h"
#include "state.h"

static WebServer srv(80);
static bool uploadOk;

static bool allowed() {
  String p = cfg("con_pass");
  if (p.length() && srv.authenticate("led", p.c_str())) return true;
  srv.requestAuthentication(DIGEST_AUTH, "led");
  return false;
}

static void reply(bool ok, const char *msg = "ok") { srv.send(ok ? 200 : 400, "text/plain", ok ? "ok\n" : msg); }

static void routes() {
  srv.on("/status", HTTP_GET, [] { if (allowed()) srv.send(200, "application/json", statusJson()); });
  srv.on("/log", HTTP_GET, [] { if (allowed()) srv.send(200, "text/plain", logText()); });
  srv.on("/config", HTTP_GET, [] {
    if (!allowed()) return;
    String s;
    for (int i = 0; const char *k = cfgKey(i); i++)
      s += String(k) + "=" + (cfgIsSecret(k) ? (cfg(k).length() ? "(set)" : "(empty)") : cfg(k)) + "\n";
    srv.send(200, "text/plain", s);
  });
  srv.on("/frame", HTTP_GET, [] {       // raw 64x64 RGB, exactly what the panel shows
    if (!allowed()) return;
    static uint8_t buf[FRAME_BYTES];
    copyFrame(buf);
    srv.send_P(200, "application/octet-stream", (const char *)buf, sizeof buf);
  });
  srv.on("/set", HTTP_POST, [] {
    if (!allowed()) return;
    String k = srv.arg("key");
    bool ok = cfgSet(k.c_str(), srv.arg("value"));
    if (ok && k.startsWith("sp_")) spotifyReset();
    if (ok && k == "tz") setenv("TZ", srv.arg("value").c_str(), 1), tzset();
    logf("console: set %s", ok ? k.c_str() : "rejected");
    reply(ok, "unknown key or bad value\n");
  });
  srv.on("/pattern", HTTP_POST, [] {
    if (!allowed()) return;
    int n = srv.arg("n").toInt();
    if (n >= -1 && n < PATTERNS) { patternSince = nowMs(); pattern = n; }
    reply(n >= -1 && n < PATTERNS, "no such pattern\n");
  });
  srv.on("/portal", HTTP_POST, [] { if (allowed()) { reply(true); wantPortal = true; } });
  srv.on("/ota", HTTP_POST, [] { if (allowed()) { reply(true); wantOta = true; } });
  srv.on("/reboot", HTTP_POST, [] { if (allowed()) reply(true), delay(300), ESP.restart(); });
  srv.on("/update", HTTP_POST,
    [] {
      if (!allowed()) return;
      reply(uploadOk, "update rejected\n");
      logf("console: update %s", uploadOk ? "installed" : "rejected");
      mode = MODE_NORMAL;
      if (uploadOk) delay(500), ESP.restart();
    },
    [] {                                // runs per chunk, before the handler above
      HTTPUpload &u = srv.upload();
      if (u.status == UPLOAD_FILE_START) {
        String p = cfg("con_pass");
        uploadOk = p.length() && srv.authenticate("led", p.c_str()) && Update.begin(UPDATE_SIZE_UNKNOWN);
        if (uploadOk) {
          otaFrac = 0;
          mode = MODE_UPDATING;
        }
      } else if (u.status == UPLOAD_FILE_WRITE && uploadOk) {
        uploadOk = Update.write(u.buf, u.currentSize) == u.currentSize;
        int total = srv.header("Content-Length").toInt();
        if (total > 0) otaFrac = (float)u.totalSize / total;
      } else if (u.status == UPLOAD_FILE_END && uploadOk) {
        uploadOk = Update.end(true);
      } else if (u.status == UPLOAD_FILE_ABORTED) {
        Update.abort();
        uploadOk = false;
        mode = MODE_NORMAL;
      }
    });
  static const char *H[] = {"Content-Length"};
  srv.collectHeaders(H, 1);
}

void consoleTick() {
  static bool ready = false;
  static int64_t check = 0;
  bool want = mode != MODE_SETUP && WiFi.status() == WL_CONNECTED;
  if (want && !consoleOn && nowMs() > check) {
    check = nowMs() + 2000;
    if (!cfg("con_pass").length()) return;
    if (!ready) routes(), ready = true;
    srv.begin();
    consoleOn = true;
  } else if (!want && consoleOn) {
    srv.stop();
    consoleOn = false;
  }
  if (consoleOn) srv.handleClient();
}
