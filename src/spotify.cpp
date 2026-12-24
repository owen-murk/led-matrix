#include "spotify.h"
#include <ArduinoJson.h>
#include <mbedtls/base64.h>
#include "art.h"
#include "config.h"
#include "http.h"
#include "palette.h"
#include "state.h"

static std::string access_;
static int64_t accessUntil = 0, dueAt = 0;
static int fails = 0, artTries = 0;
static std::string itemId;
static bool haveItem = false;
static esp_http_client_handle_t api = nullptr;
static volatile bool resetAsked = false;

void spotifyReset() { resetAsked = true; }
bool spotifyConfigured() { return cfg("sp_refresh").length() && cfg("sp_client_id").length(); }

static void setAuthFailed(bool f) {
  Lock l;
  shared.authFailed = f;
}

static int backoff() {                  // 3, 6, 12, 24, 48, 60, 60... seconds
  int s = 3 << std::min(fails, 5);
  fails++;
  return std::min(s, 60) * 1000;
}

static std::string urlenc(const String &s) {
  std::string o;
  char b[4];
  for (unsigned char c : s) {
    if (isalnum(c) || strchr("-_.~", c)) o += c;
    else snprintf(b, sizeof b, "%%%02X", c), o += b;
  }
  return o;
}

// Returns 0 on success, otherwise how long to wait (ms) before trying again.
static int64_t refreshAccess() {
  String id = cfg("sp_client_id"), secret = cfg("sp_secret"), rt = cfg("sp_refresh");
  constexpr int64_t SIX_HOURS = 6 * 3600 * 1000LL;
  if (!spotifyConfigured()) {
    setAuthFailed(true);
    return SIX_HOURS;
  }
  String pair = id + ":" + secret;
  std::vector<unsigned char> b64(pair.length() * 4 / 3 + 8);
  size_t n = 0;
  mbedtls_base64_encode(b64.data(), b64.size(), &n, (const unsigned char *)pair.c_str(), pair.length());
  Resp r;
  bool ok = httpReq(HTTP_METHOD_POST, "https://accounts.spotify.com/api/token",
                    {{"Authorization", "Basic " + std::string((char *)b64.data(), n)},
                     {"Content-Type", "application/x-www-form-urlencoded"}},
                    "grant_type=refresh_token&refresh_token=" + urlenc(rt), r);
  JsonDocument d;
  if (ok) deserializeJson(d, r.body);
  if (ok && r.status == 200 && d["access_token"].is<const char *>()) {
    access_ = d["access_token"].as<const char *>();
    accessUntil = nowMs() + ((d["expires_in"] | 3600) - 60) * 1000LL;
    if (d["refresh_token"].is<const char *>()) cfgSet("sp_refresh", d["refresh_token"].as<const char *>());
    setAuthFailed(false);
    logf("spotify: signed in");
    return 0;
  }
  const char *e = d["error"].is<const char *>() ? d["error"].as<const char *>() : "";
  if (ok && r.status / 100 == 4 && r.status != 429) {   // rejected: the user must sign in again
    logf("spotify: sign-in rejected (%d %s)", r.status, e);
    setAuthFailed(true);
    return SIX_HOURS;
  }
  logf("spotify: token request failed (%d)", lastHttp);
  return r.status == 429 && r.retryAfter ? r.retryAfter * 1000LL : backoff();
}

static std::string pickImage(JsonVariantConst item) {
  JsonArrayConst imgs = item["album"]["images"].as<JsonArrayConst>();
  if (!imgs.size()) imgs = item["images"].as<JsonArrayConst>();
  const char *best = nullptr, *big = nullptr;
  int bw = 1 << 30, gw = -1;
  for (JsonVariantConst i : imgs) {
    const char *u = i["url"];
    int w = i["width"] | 9999;
    if (!u) continue;
    if (w >= ART && w < bw) bw = w, best = u;
    if (w > gw) gw = w, big = u;
  }
  return best ? best : big ? big : "";
}

static bool loadArt(const std::string &url, uint8_t *art, Palette &pal) {
  Resp r;
  if (url.empty()) return false;
  if (!httpReq(HTTP_METHOD_GET, url.c_str(), {}, "", r, 600000) || r.status != 200) return false;
  if (!decodeArt((uint8_t *)r.body.data(), r.body.size(), art)) return false;
  pal = kmeansPalette(art);
  return true;
}

static int64_t poll() {
  const int64_t normal = live.pollS * 1000LL;
  if (access_.empty() || nowMs() >= accessUntil)
    if (int64_t wait = refreshAccess()) return wait;

  Resp r;
  bool ok = false;
  int64_t t0 = 0, t1 = 0;
  for (int i = 0; i < 2; i++) {
    t0 = nowMs();
    // Without additional_types Spotify returns no item for podcasts.
    ok = httpReq(HTTP_METHOD_GET,
                 "https://api.spotify.com/v1/me/player/currently-playing?additional_types=track,episode",
                 {{"Authorization", "Bearer " + access_}}, "", r, 262144, &api);
    t1 = nowMs();
    if (!ok || r.status != 401) break;
    access_.clear();
    if (i == 0) if (int64_t wait = refreshAccess()) return wait;
  }
  if (!ok || r.status >= 500) {
    logf("spotify: poll failed (%d)", lastHttp);
    return backoff();
  }
  if (r.status == 429) {
    int s = std::max(r.retryAfter, 5);
    logf("spotify: rate limited, waiting %d s%s", s, r.body.find("QUOTA") != std::string::npos ? " (quota)" : "");
    return s * 1000LL;
  }
  if (r.status != 200 && r.status != 204) {   // 401 twice, 403 (user not on the app's list), ...
    logf("spotify: unexpected status %d", r.status);
    if (r.status == 401 || r.status == 403) setAuthFailed(true);
    return 60000;
  }
  setAuthFailed(false);
  fails = 0;

  JsonDocument filter, d;
  filter["is_playing"] = filter["progress_ms"] = true;
  JsonObject fi = filter["item"].to<JsonObject>();
  fi["id"] = fi["uri"] = fi["duration_ms"] = fi["images"] = true;
  fi["album"]["images"] = true;
  if (r.status == 200 && deserializeJson(d, r.body, DeserializationOption::Filter(filter))) {
    logf("spotify: unreadable reply");
    return backoff();
  }
  JsonVariantConst item = d["item"];
  if (r.status == 204 || item.isNull()) {     // nothing playing, or an ad
    Lock l;
    shared.playing = false;
    return normal;
  }

  std::string id = item["id"].is<const char *>() ? item["id"].as<const char *>() : (item["uri"] | "local");
  bool changed = !haveItem || id != itemId;
  if (changed) artTries = 0;
  bool haveArt;
  {
    Lock l;
    haveArt = shared.hasArt;
  }
  static uint8_t art[ART_BYTES];
  static Palette pal;
  bool loaded = false, tried = false;
  if (changed || (!haveArt && artTries < 5)) {
    tried = true;
    artTries++;
    loaded = loadArt(pickImage(item), art, pal);
    if (loaded) logf("spotify: new track, art ready in %lld ms", nowMs() - t1);
    else logf("spotify: no album art (try %d)", artTries);
    itemId = id;
    haveItem = true;
  }
  Lock l;
  if (tried) {
    shared.hasArt = loaded;
    if (loaded) memcpy(shared.art, art, sizeof art), shared.pal = pal;
  }
  shared.progressMs = d["progress_ms"] | 0;
  shared.durationMs = std::max(1, item["duration_ms"] | 1);
  shared.playing = d["is_playing"] | false;
  shared.fetchedMs = t1;
  if (shared.playing) shared.lastPlayingMs = nowMs();
  return std::max<int64_t>(200, normal - (nowMs() - t0));
}

void spotifyTick() {
  if (resetAsked) {
    resetAsked = false;
    access_.clear();
    fails = 0;
    dueAt = 0;
  }
  if (nowMs() < dueAt) return;
  dueAt = nowMs() + poll();
}
