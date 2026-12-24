#!/usr/bin/env python3
"""Talk to a frame on the same network (the ESP32 has no SSH; this is its stand-in).

  tools/device.py NAME status | logs | config
  tools/device.py NAME screenshot [file.png]     exactly what the panel shows
  tools/device.py NAME pattern N                 0-5 wiring tests, 6 playing, 7 paused, 8 idle, 9 no album art, -1 off
  tools/device.py NAME set KEY VALUE             e.g. set brightness 0.5
  tools/device.py NAME update                    install the firmware you just built
  tools/device.py NAME ota | portal | reboot
  .venv/bin/python tools/device.py NAME verify   compare the frame with the Python simulator

The first time, add the address:  tools/device.py NAME --host led-a1b2c3.local status
"""
import hashlib, json, pathlib, re, secrets, socket, struct, sys, time, types, urllib.error, urllib.parse, urllib.request, zlib

ROOT = pathlib.Path(__file__).resolve().parent.parent


class Device:
    def __init__(self, name, host=None):
        path = ROOT / "dist" / name / "device.json"
        if not path.exists():
            sys.exit(f"No frame called {name!r}. Make it with tools/provision.py first.")
        meta = json.loads(path.read_text())
        if host and host != meta.get("host"):
            meta["host"] = host
            path.write_text(json.dumps(meta, indent=2))
        if "host" not in meta:
            sys.exit("Add --host once: the device ID (led-xxxxxx.local) or the IP address from your router.")
        # Look the name up once, IPv4 only: macOS waits 5 s per request for an IPv6 answer.
        name, _, port = meta["host"].partition(":")
        try:
            ip = socket.gethostbyname(name)
        except OSError:
            sys.exit(f"Cannot find {name}. Is it on, and are you on the same network as it?")
        self.base, self.pw, self.challenge = f"http://{ip}" + (port and ":" + port), meta["password"], None

    def _auth(self, method, path):
        c, nc, cn = self.challenge, "00000001", secrets.token_hex(8)
        h = lambda s: hashlib.md5(s.encode()).hexdigest()
        resp = h(":".join([h(f"led:{c['realm']}:{self.pw}"), c["nonce"], nc, cn, "auth", h(f"{method}:{path}")]))
        return (f'Digest username="led", realm="{c["realm"]}", nonce="{c["nonce"]}", uri="{path}", '
                f'algorithm=MD5, qop=auth, nc={nc}, cnonce="{cn}", response="{resp}", opaque="{c["opaque"]}"')

    def request(self, method, path, body=None, headers=None, timeout=15):
        # Get the challenge first so a firmware upload is never sent twice.
        if not self.challenge:
            try:
                urllib.request.urlopen(self.base + "/status", timeout=timeout)
            except urllib.error.HTTPError as e:
                if e.code != 401: raise
                self.challenge = dict(re.findall(r'(\w+)="([^"]*)"', e.headers["WWW-Authenticate"]))
        req = urllib.request.Request(self.base + path, body, {**(headers or {}), "Authorization": self._auth(method, path)},
                                     method=method)
        return urllib.request.urlopen(req, timeout=timeout).read()

    def get(self, path): return self.request("GET", path)

    def post(self, path, **form):
        return self.request("POST", path, urllib.parse.urlencode(form).encode(),
                            {"Content-Type": "application/x-www-form-urlencoded"})

    def update(self, fw):
        b = secrets.token_hex(12)
        body = (f'--{b}\r\nContent-Disposition: form-data; name="fw"; filename="firmware.bin"\r\n'
                f'Content-Type: application/octet-stream\r\n\r\n').encode() + fw + f"\r\n--{b}--\r\n".encode()
        return self.request("POST", "/update", body, {"Content-Type": f"multipart/form-data; boundary={b}"}, 180)


def png(rgb, scale=8):
    rows = []
    for y in range(64):
        row = b"".join(rgb[(y * 64 + x) * 3:(y * 64 + x) * 3 + 3] * scale for x in range(64))
        rows += [b"\0" + row] * scale
    chunk = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 64 * scale, 64 * scale, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(b"".join(rows))) + chunk(b"IEND", b""))


def reference(n):
    """Simulator frame for test screen n (6 playing, 7 paused, 8 idle)."""
    import numpy as np
    sys.path.insert(0, str(ROOT / "tools/sim"))
    import spotify_matrix as sim
    y, x = np.mgrid[0:32, 0:32]
    art = np.stack([x * 8, y * 8, (x ^ y) * 8], -1).astype(float)
    st = sim.State()
    st.art, st.palette, st.progress_ms, st.duration_ms = art, sim.kmeans_palette(art), 400, 1000
    st.playing, st.fetched_at, st.last_playing_at = n == 6, 1000.0, None if n == 8 else 1000.0
    sim.time = types.SimpleNamespace(monotonic=lambda: 1000.0,
                                     localtime=lambda: time.struct_time((2026, 1, 1, 12, 45, 0, 0, 1, 0)))
    return sim.build_frame(st, 12.34, 0.7)


def verify(dev):
    import numpy as np
    dev.post("/set", key="brightness", value="0.7")
    bad = 0
    for n, label in ((6, "playing"), (7, "paused"), (8, "idle")):
        dev.post("/pattern", n=n)
        time.sleep(0.5)
        got = np.frombuffer(dev.get("/frame"), np.uint8).reshape(64, 64, 3).astype(int)
        d = np.abs(got - reference(n).astype(int))
        good = d.max() <= 1
        bad += not good
        print(f"{label}: {'match' if good else 'DIFFERENT'} (largest difference {d.max()}, identical {(d == 0).mean():.2%})")
    dev.post("/pattern", n=-1)
    return bad


def main():
    args = sys.argv[1:]
    host = None
    if "--host" in args:
        i = args.index("--host")
        host = args[i + 1]
        del args[i:i + 2]
    if len(args) < 2:
        sys.exit(__doc__)
    dev, cmd, rest = Device(args[0], host), args[1], args[2:]
    try:
        if cmd == "status": print(json.dumps(json.loads(dev.get("/status")), indent=2))
        elif cmd in ("logs", "config"): print(dev.get("/log" if cmd == "logs" else "/config").decode())
        elif cmd == "screenshot":
            out = pathlib.Path(rest[0] if rest else ROOT / "dist" / args[0] / "screen.png")
            out.write_bytes(png(dev.get("/frame")))
            print(out)
        elif cmd == "pattern": print(dev.post("/pattern", n=rest[0]).decode())
        elif cmd == "set": print(dev.post("/set", key=rest[0], value=rest[1]).decode())
        elif cmd == "update":
            print(dev.update((ROOT / ".pio/build/matrix/firmware.bin").read_bytes()).decode())
            print("Restarting. It confirms itself within a minute, or goes back to the old version.")
        elif cmd in ("ota", "portal", "reboot"): print(dev.post("/" + cmd).decode())
        elif cmd == "verify": sys.exit(verify(dev))
        else: sys.exit(__doc__)
    except urllib.error.HTTPError as e:
        sys.exit(f"Frame answered {e.code}: {e.read().decode(errors='replace').strip()}")
    except OSError as e:
        sys.exit(f"Cannot reach the frame: {e}. Are you on the same network as it?")


if __name__ == "__main__":
    main()
