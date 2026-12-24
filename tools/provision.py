#!/usr/bin/env python3
"""Build ONE file that sets up one frame: firmware + its private settings.

  .venv-pio/bin/python tools/provision.py bench --no-spotify      # hardware bring-up
  .venv-pio/bin/python tools/provision.py mom --tz eastern        # signs in to Spotify

Writes dist/<name>/led-<name>.bin (flash at address 0x0) and dist/<name>/device.json
(used by tools/device.py). Both hold passwords or tokens: dist/ is git-ignored, and
you should delete copies from the flashing computer afterwards.

With --push the settings go over Wi-Fi to a frame that is already running, instead.
"""
import argparse, base64, csv, getpass, http.server, json, os, pathlib, re, secrets, subprocess, sys
import tempfile, time, urllib.error, urllib.parse, urllib.request, webbrowser

ROOT = pathlib.Path(__file__).resolve().parent.parent
FACTORY = ROOT / ".pio/build/matrix/firmware.factory.bin"
NVS_AT, NVS_SIZE = 0x9000, 0x5000            # must match partitions.csv
REDIRECT = "http://127.0.0.1:8888/callback"
SCOPE = "user-read-currently-playing user-read-playback-state"
ZONES = {"eastern": "EST5EDT,M3.2.0,M11.1.0", "central": "CST6CDT,M3.2.0,M11.1.0",
         "mountain": "MST7MDT,M3.2.0,M11.1.0", "arizona": "MST7", "pacific": "PST8PDT,M3.2.0,M11.1.0",
         "alaska": "AKST9AKDT,M3.2.0,M11.1.0", "hawaii": "HST10"}


def spotify_signin():
    cid = os.environ.get("SPOTIPY_CLIENT_ID") or input("Spotify client ID: ").strip()
    sec = os.environ.get("SPOTIPY_CLIENT_SECRET") or getpass.getpass("Spotify client secret (hidden): ").strip()
    state, got = secrets.token_urlsafe(16), {}

    class Handler(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            u = urllib.parse.urlparse(self.path)
            q = dict(urllib.parse.parse_qsl(u.query))
            ok = u.path == "/callback" and q.get("state") == state
            if ok:
                got.update(q)
            self.send_response(200 if ok else 404)
            self.end_headers()
            self.wfile.write(b"Done. You can close this tab." if ok and "code" in q else b"Not signed in.")

        def log_message(self, *a): pass

    srv = http.server.HTTPServer(("127.0.0.1", 8888), Handler)
    srv.timeout = 1
    url = "https://accounts.spotify.com/authorize?" + urllib.parse.urlencode(dict(
        client_id=cid, response_type="code", redirect_uri=REDIRECT, scope=SCOPE, state=state, show_dialog="true"))
    print("The RECIPIENT signs in with their own Spotify account. Opening the browser; if it does not open, use:\n" + url)
    webbrowser.open(url)
    end = time.time() + 300
    while not got and time.time() < end:
        srv.handle_request()
    srv.server_close()
    if "code" not in got:
        sys.exit(f"Spotify sign-in did not finish ({got.get('error', 'timed out')}).")
    auth = base64.b64encode(f"{cid}:{sec}".encode()).decode()
    req = urllib.request.Request("https://accounts.spotify.com/api/token", urllib.parse.urlencode(dict(
        grant_type="authorization_code", code=got["code"], redirect_uri=REDIRECT)).encode(),
        {"Authorization": "Basic " + auth})
    try:
        tok = json.load(urllib.request.urlopen(req, timeout=15))
        check = urllib.request.Request("https://api.spotify.com/v1/me/player/currently-playing",
                                       headers={"Authorization": "Bearer " + tok["access_token"]})
        print("Spotify accepts this account (status %d)." % urllib.request.urlopen(check, timeout=15).status)
    except urllib.error.HTTPError as e:
        sys.exit(f"Spotify refused with status {e.code}. 400: check the client ID and secret. "
                 "403: add this person under User Management in the Spotify dashboard.")
    return {"sp_client_id": cid, "sp_secret": sec, "sp_refresh": tok["refresh_token"],
            "sp_auth_at": str(int(time.time()))}


def nvs_image(values):
    with tempfile.TemporaryDirectory() as d:
        src, out = pathlib.Path(d, "nvs.csv"), pathlib.Path(d, "nvs.bin")
        with open(src, "w", newline="") as f:
            w = csv.writer(f)
            w.writerows([["key", "type", "encoding", "value"], ["cfg", "namespace", "", ""]])
            w.writerows([k, "data", "string", v] for k, v in values.items() if v != "")
        r = subprocess.run([sys.executable, "-m", "esp_idf_nvs_partition_gen", "generate", src, out, hex(NVS_SIZE)],
                           capture_output=True, text=True)
        if r.returncode:
            sys.exit("NVS image failed. Run: .venv-pio/bin/pip install esp-idf-nvs-partition-gen\n" + r.stderr[-400:])
        return out.read_bytes()


def build_image(values):
    img = bytearray(FACTORY.read_bytes())
    nvs = nvs_image(values)
    assert len(nvs) == NVS_SIZE and set(img[NVS_AT:NVS_AT + NVS_SIZE]) == {0xFF}, "unexpected image layout"
    img[NVS_AT:NVS_AT + NVS_SIZE] = nvs
    return bytes(img)


def write_private(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, "wb") as f:
        f.write(data)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("name", help="short name for this frame, e.g. mom")
    ap.add_argument("--tz", default="central", help="/".join(ZONES) + " or a POSIX TZ string")
    ap.add_argument("--wifi", metavar="SSID", help="preload a Wi-Fi network (asks for the password)")
    ap.add_argument("--no-spotify", action="store_true",
                    help="skip the sign-in here; the recipient can use their renew.py link instead")
    ap.add_argument("--ota-url", default="https://github.com/owen-murk/led-matrix/releases/latest/download/manifest.json",
                    help="where the frame looks for updates; '' turns them off")
    ap.add_argument("--webhook-url", default="")
    ap.add_argument("--push", action="store_true", help="send to a running frame over Wi-Fi")
    a = ap.parse_args()
    if not re.fullmatch(r"[a-z0-9-]{1,20}", a.name):
        ap.error("name: use a-z, 0-9 and - only")

    meta_path = ROOT / "dist" / a.name / "device.json"
    meta = json.loads(meta_path.read_text()) if meta_path.exists() else {"password": secrets.token_urlsafe(12)}
    values = {"tz": ZONES.get(a.tz.lower(), a.tz), "ota_url": a.ota_url, "webhook_url": a.webhook_url}
    if a.wifi:
        values |= {"wifi_ssid": a.wifi, "wifi_pass": getpass.getpass(f"Password for {a.wifi} (hidden): ")}
    if meta.get("renew_key"):
        page = json.loads((ROOT / "dist/renew.json").read_text())["url"]
        values |= {"renew_url": f"{page}/frame/{a.name}", "renew_key": meta["renew_key"]}
    if not a.no_spotify:
        values |= spotify_signin()

    if a.push:
        from device import Device
        dev = Device(a.name)
        for k, v in values.items():
            if v:
                dev.post("/set", key=k, value=v)
        return print("Settings sent.")

    if not FACTORY.exists():
        sys.exit("Build first: .venv-pio/bin/pio run")
    values["con_pass"] = meta["password"]
    out = meta_path.with_name(f"led-{a.name}.bin")
    write_private(out, build_image(values))
    write_private(meta_path, json.dumps(meta, indent=2).encode())
    print(f"Wrote {out}\nFlash it at address 0x0 (see FLASHING.md).")


if __name__ == "__main__":
    main()
