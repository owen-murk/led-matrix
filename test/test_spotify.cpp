// Runs the real src/spotify.cpp against scripted replies. Built by test/run.sh.
#include <algorithm>
#include <functional>
#include <map>
#include "../src/art.h"
#include "../src/config.h"
#include "../src/http.h"
#include "../src/palette.h"
#include "../src/renew.h"
#include "../src/spotify.h"
#include "../src/state.h"

int64_t fakeUs = 1000000;
Shared shared; SemaphoreHandle_t sharedMtx; Live live;
volatile int lastHttp = 0;
std::map<std::string, std::string> store;
String cfg(const char *k) { return store[k]; }
bool cfgSet(const char *k, const String &v) { if (strlen(k) > 15) return false; store[k] = v; return true; }
void logf(const char *, ...) {}
bool artOk = true;
bool decodeArt(uint8_t *, int, uint8_t *o) { memset(o, 7, ART_BYTES); return artOk; }
Palette kmeansPalette(const uint8_t *) { return DEFAULT_PAL; }
const Palette DEFAULT_PAL = {4, {}};

int bad = 0;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); bad++; } } while (0)
int tokens, polls, arts; std::string lastArt, lastPollUrl;
std::function<Resp()> onToken, onPoll;
std::vector<std::string> renews; std::string pending; long pendingAt = 0; bool pageUp = true;
bool netUp = true;
bool httpReq(esp_http_client_method_t, const char *u, const Headers &h, const std::string &, Resp &r, size_t, esp_http_client_handle_t *) {
  std::string url = u;
  if (!netUp) { lastHttp = -1; return false; }
  if (url.find("api/token") != std::string::npos) tokens++, r = onToken();
  else if (url.find("https://page/") == 0) {   // behaves like renew/src/index.ts
    renews.push_back(url);
    CHECK(h.size() == 1 && h[0].second == "Bearer rk");
    long have = atol(url.substr(url.find("have=") + 5).c_str());
    if (!pageUp) r.status = 500;
    else if (pending.empty() || have >= pendingAt) pending.clear(), r.status = 204;
    else r.status = 200, r.body = R"({"client_id":"i2","client_secret":"s2","refresh_token":")" + pending + R"(","auth_at":)" + std::to_string(pendingAt) + "}";
  }
  else if (url.find("currently-playing") != std::string::npos) polls++, lastPollUrl = url, r = onPoll();
  else { arts++; lastArt = url; r.status = 200; r.body = "x"; }
  lastHttp = r.status;
  return true;
}
Resp R(int s, std::string b = "", int ra = 0) { Resp r; r.status = s; r.body = b; r.retryAfter = ra; return r; }
Resp tok() { return R(200, R"({"access_token":"A","expires_in":3600})"); }
std::string track(const char *id, bool play = true, int prog = 5000) {
  return std::string(R"({"is_playing":)") + (play ? "true" : "false") + R"(,"progress_ms":)" + std::to_string(prog) +
    R"(,"item":{"id":")" + id + R"(","duration_ms":200000,"album":{"images":[{"url":"big","width":640},{"url":"small","width":64},{"url":"mid","width":300}]}}})";
}
void run(double s) { for (int64_t end = fakeUs + s * 1e6; fakeUs < end; fakeUs += 50000) { renewTick(); spotifyTick(); } }
void fresh() { spotifyReset(); tokens = polls = arts = 0; netUp = artOk = true; onToken = tok; run(0.1); tokens = polls = arts = 0; }

int main() {
  // Not provisioned: red dot, no traffic.
  run(10); CHECK(shared.authFailed && polls == 0 && tokens == 0);
  store = {{"sp_client_id", "i"}, {"sp_secret", "s"}, {"sp_refresh", "r1"}};
  onToken = [] { return R(200, R"({"access_token":"A","expires_in":3600,"refresh_token":"r2"})"); };
  onPoll = [] { return R(200, track("t1")); };
  spotifyReset(); run(1);
  CHECK(!shared.authFailed && tokens == 1 && store["sp_refresh"] == "r2");         // rotated token saved
  CHECK(shared.hasArt && lastArt == "small" && shared.playing && shared.progressMs == 5000 && shared.durationMs == 200000);
  CHECK(lastPollUrl.find("additional_types") != std::string::npos);
  polls = 0; run(30); CHECK(polls >= 9 && polls <= 11 && arts == 1);               // every 3 s, art fetched once
  onPoll = [] { return R(200, track("t2")); }; run(3.1); CHECK(arts == 2);          // new track within one poll
  auto lp = shared.lastPlayingMs; onPoll = [] { return R(200, track("t2", false)); };
  run(3.1); lp = shared.lastPlayingMs; run(20); CHECK(!shared.playing && shared.lastPlayingMs == lp && shared.hasArt);
  onPoll = [] { return R(204); }; run(4); CHECK(!shared.playing && shared.hasArt);
  onPoll = [] { return R(200, R"({"is_playing":true,"item":null})"); }; run(4); CHECK(!shared.playing);   // ad
  // Podcast: images are on the item itself.
  onPoll = [] { return R(200, R"({"is_playing":true,"progress_ms":1,"item":{"id":"ep","duration_ms":9,"images":[{"url":"pod","width":64}]}})"); };
  run(4); CHECK(lastArt == "pod" && shared.playing);
  // Local file: no id, no art, must not crash; art retries are limited.
  arts = 0; onPoll = [] { return R(200, R"({"is_playing":true,"item":{"id":null,"uri":"spotify:local:x","duration_ms":0,"album":{"images":[]}}})"); };
  run(60); CHECK(!shared.hasArt && arts == 0 && shared.durationMs == 1);
  // Broken art: 5 tries, then stop.
  fresh(); artOk = false; arts = 0; onPoll = [] { return R(200, track("t9")); }; run(120); CHECK(arts == 5 && !shared.hasArt);
  // Expired access token: refresh once and carry on.
  artOk = true; int n = 0; fresh(); onPoll = [&] { return ++n == 1 ? R(401) : R(200, track("t3")); };
  run(3.2); CHECK(tokens == 1 && !shared.authFailed && shared.playing);
  // Hour passes: proactive refresh.
  fresh(); onPoll = [] { return R(200, track("t3")); }; run(3700); CHECK(tokens == 1 || tokens == 2);
  // 429 waits exactly as told.
  fresh(); onPoll = [] { return R(429, "", 120); }; run(3.1); polls = 0; run(110); CHECK(polls == 0); run(15); CHECK(polls == 1);
  // 5xx and network loss back off, capped at 60 s, and recover.
  run(120); fresh(); onPoll = [] { return R(503); }; run(600); CHECK(polls >= 11 && polls <= 16);
  onPoll = [] { return R(200, track("t4")); }; run(61); CHECK(shared.playing);
  netUp = false; run(300); netUp = true; run(61); CHECK(shared.playing && !shared.authFailed);
  // Revoked sign-in: red dot, retry every 6 h only, recovers after new credentials.
  onToken = [] { return R(400, R"({"error":"invalid_grant"})"); }; onPoll = [] { return R(401); };
  run(5); CHECK(shared.authFailed); tokens = polls = 0; run(6 * 3600 - 60); CHECK(tokens == 0 && polls == 0);
  run(120); CHECK(tokens == 1);
  CHECK(store["sp_refresh"] == "r2");
  onToken = tok; onPoll = [] { return R(200, track("t5")); }; spotifyReset(); run(1); CHECK(!shared.authFailed && shared.playing);
  // Token server outage is not treated as a revoked sign-in.
  onToken = [] { return R(503); }; spotifyReset(); run(30); CHECK(!shared.authFailed);
  // Garbage body.
  onToken = tok; spotifyReset(); onPoll = [] { return R(200, "<html>"); }; run(30); CHECK(!shared.authFailed);
  // Renewal page. Working login: asks once per 6 h.
  store["renew_url"] = "https://page/frame/mom"; store["renew_key"] = "rk"; store["sp_auth_at"] = "100";
  onToken = tok; onPoll = [] { return R(200, track("t6")); }; spotifyReset(); run(6 * 3600 + 60); renews.clear();
  run(12 * 3600); CHECK(renews.size() == 2 && renews[0] == "https://page/frame/mom?have=100");
  // Login dies: asks within a minute, then every minute, without bothering Spotify.
  onToken = [] { return R(400, R"({"error":"invalid_grant"})"); }; spotifyReset(); renews.clear(); run(300);
  CHECK(shared.authFailed && renews.size() >= 5 && renews.size() <= 6);
  // Page down, then the person signs in: saved, confirmed, music back within a minute.
  pageUp = false; run(120); CHECK(shared.authFailed); pageUp = true;
  pending = "r9"; pendingAt = 200; onToken = tok; renews.clear(); run(61);
  CHECK(!shared.authFailed && shared.playing && store["sp_refresh"] == "r9" && store["sp_client_id"] == "i2" && store["sp_auth_at"] == "200");
  CHECK(pending.empty() && renews.back() == "https://page/frame/mom?have=200");
  // Renewed early, while the old login still works: collected at the next check.
  pending = "r10"; pendingAt = 300; run(6 * 3600 + 60); CHECK(store["sp_refresh"] == "r10" && !shared.authFailed && pending.empty());
  // A gift with no login at all is set up from the link alone.
  store.erase("sp_refresh"); store.erase("sp_client_id"); store.erase("sp_secret"); store.erase("sp_auth_at");
  spotifyReset(); run(5); CHECK(shared.authFailed); pending = "r11"; pendingAt = 400; run(61); CHECK(shared.playing && !shared.authFailed);
  // No page configured: never asks.
  store.erase("renew_url"); renews.clear(); run(7 * 3600); CHECK(renews.empty());
  puts(bad ? "spotify: FAILED" : "spotify: all checks passed");
  return bad != 0;
}
