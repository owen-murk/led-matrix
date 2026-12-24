// The owner texts a link (renew/ is the web page), the recipient signs in, and
// the new login waits there until this frame collects it.
#include "renew.h"
#include <ArduinoJson.h>
#include "config.h"
#include "http.h"
#include "spotify.h"
#include "state.h"

static int64_t dueAt = 0;
static bool wasBroken = false;

static bool ask(const String &url, const String &key, const String &have, Resp &r) {
  return httpReq(HTTP_METHOD_GET, (url + "?have=" + have).c_str(),
                 {{"Authorization", std::string("Bearer ") + key.c_str()}}, "", r, 8192);
}

void renewTick() {
  bool broken = !spotifyConfigured();
  {
    Lock l;
    broken = broken || shared.authFailed;
  }
  if (broken && !wasBroken) dueAt = 0;      // just lost the login: look right away
  wasBroken = broken;
  if (nowMs() < dueAt) return;
  dueAt = nowMs() + (broken ? 60000 : 6 * 3600 * 1000LL);
  String url = cfg("renew_url"), key = cfg("renew_key");
  if (!url.length() || !key.length()) return;

  Resp r;
  if (!ask(url, key, cfg("sp_auth_at"), r) || (r.status != 200 && r.status != 204)) {
    logf("renew: page unavailable (%d)", lastHttp);
    if (!broken) dueAt = nowMs() + 3600000;
    return;
  }
  if (r.status == 204) return;
  JsonDocument d;
  const char *id, *secret, *token;
  long at;
  if (deserializeJson(d, r.body) || !(id = d["client_id"]) || !(secret = d["client_secret"]) ||
      !(token = d["refresh_token"]) || !*token || (at = d["auth_at"] | 0L) <= 0) {
    logf("renew: unreadable reply");
    return;
  }
  // sp_auth_at goes last: if power is lost before it is saved, the frame asks again.
  String when = String(at);
  if (!cfgSet("sp_client_id", id) || !cfgSet("sp_secret", secret) || !cfgSet("sp_refresh", token) ||
      !cfgSet("sp_auth_at", when)) {
    logf("renew: could not save the new login");
    return;
  }
  logf("renew: new Spotify login saved");
  spotifyReset();
  ask(url, key, when, r);                   // confirms it, so the page deletes its copy
}
